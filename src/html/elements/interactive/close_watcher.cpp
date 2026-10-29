// HTML §6.7.1 close requests and close watchers.
#include "html/elements/interactive/close_watcher.h"

#include <algorithm>

#include "dom/event.h"

namespace web::html {

namespace {
const char kManagerKey = 0;
HistoryActionActivationQuery g_activationQuery = nullptr;
ConsumeHistoryActionActivation g_consumeActivation = nullptr;

// "Fully active" approximated as having a browsing context host.
bool fullyActive(const dom::Document& document) { return document.host() != nullptr; }
}  // namespace

void setHistoryActionActivationQuery(HistoryActionActivationQuery query) { g_activationQuery = query; }
void setConsumeHistoryActionActivation(ConsumeHistoryActionActivation consume) { g_consumeActivation = consume; }

// --- CloseWatcherManager --------------------------------------------------------------------------------------------

CloseWatcherManager& CloseWatcherManager::of(dom::Document& document) {
  if (RefCountedBase* data = document.supplement(&kManagerKey)) return static_cast<CloseWatcherManager&>(*data);
  RefPtr<CloseWatcherManager> manager = adoptRef(new CloseWatcherManager());
  CloseWatcherManager& result = *manager;
  document.setSupplement(&kManagerKey, std::move(manager));
  return result;
}

bool CloseWatcherManager::contains(const InternalCloseWatcher& watcher) const {
  for (const auto& group : groups_)
    for (const auto& w : group)
      if (w.get() == &watcher) return true;
  return false;
}

// HTML §6.7.1.1 "process close watchers".
bool CloseWatcherManager::processCloseWatchers() {
  RefPtr<CloseWatcherManager> keep(this);
  bool processed = false;
  if (!groups_.empty()) {
    std::vector<RefPtr<InternalCloseWatcher>> group = groups_.back();
    for (auto it = group.rbegin(); it != group.rend(); ++it) {
      if ((*it)->isEnabled()) processed = true;
      if (!(*it)->requestClose(true)) break;
    }
  }
  if (allowedGroups_ > 1) --allowedGroups_;
  return processed;
}

// HTML §6.7.1.1 "notify the close watcher manager about user activation".
void CloseWatcherManager::notifyUserActivation() {
  if (nextUserInteractionAllowsNewGroup_) ++allowedGroups_;
  nextUserInteractionAllowsNewGroup_ = false;
}

// --- InternalCloseWatcher -------------------------------------------------------------------------------------------

// HTML §6.7.1.2 "establish a close watcher".
RefPtr<InternalCloseWatcher> InternalCloseWatcher::establish(dom::Document& document, CancelAction cancel, CloseAction close,
                                                             EnabledState enabled) {
  RefPtr<InternalCloseWatcher> watcher =
      adoptRef(new InternalCloseWatcher(document, std::move(cancel), std::move(close), std::move(enabled)));
  CloseWatcherManager& manager = CloseWatcherManager::of(document);
  watcher->managerAlive_ = manager.alive_;
  if (manager.groups_.size() < manager.allowedGroups_)
    manager.groups_.push_back({watcher});
  else
    manager.groups_.back().push_back(watcher);
  manager.nextUserInteractionAllowsNewGroup_ = true;
  return watcher;
}

dom::Document* InternalCloseWatcher::document() const {
  std::shared_ptr<bool> alive = managerAlive_.lock();
  return alive && *alive ? document_ : nullptr;
}

bool InternalCloseWatcher::isActive() const {
  dom::Document* doc = document();
  return !destroyed_ && doc && CloseWatcherManager::of(*doc).contains(*this);
}

// HTML §6.7.1.2 "request to close".
bool InternalCloseWatcher::requestClose(bool requireHistoryActionActivation) {
  RefPtr<InternalCloseWatcher> keep(this);
  if (!isActive()) return true;
  if (!isEnabled()) return true;
  if (runningCancel_) return true;
  dom::Document& document = *this->document();
  RefPtr<dom::Document> keepDocument(&document);
  if (!fullyActive(document)) return true;
  CloseWatcherManager& manager = CloseWatcherManager::of(document);
  bool canPreventClose = !requireHistoryActionActivation ||
                         (manager.groups_.size() < manager.allowedGroups_ && g_activationQuery && g_activationQuery(document));
  runningCancel_ = true;
  bool shouldContinue = cancel_ ? cancel_(canPreventClose) : true;
  runningCancel_ = false;
  if (!shouldContinue) {
    if (canPreventClose && g_consumeActivation) g_consumeActivation(document);
    // A cancel action that prevented a close it could not prevent is ignored (Chrome closes anyway).
    if (canPreventClose) return false;
  }
  close();
  return true;
}

// HTML §6.7.1.2 "close".
void InternalCloseWatcher::close() {
  RefPtr<InternalCloseWatcher> keep(this);
  if (!isActive() || !isEnabled() || !fullyActive(*document())) return;
  destroy();
  CloseAction action = close_;
  if (action) action();
}

// HTML §6.7.1.2 "destroy": remove from every group, then drop the empty groups.
void InternalCloseWatcher::destroy() {
  if (destroyed_) return;
  destroyed_ = true;
  RefPtr<InternalCloseWatcher> keep(this);
  if (dom::Document* doc = document()) {
    if (RefCountedBase* data = doc->supplement(&kManagerKey)) {
      auto& groups = static_cast<CloseWatcherManager&>(*data).groups_;
      for (auto& group : groups)
        group.erase(std::remove_if(group.begin(), group.end(), [&](const RefPtr<InternalCloseWatcher>& w) { return w.get() == this; }),
                    group.end());
      groups.erase(std::remove_if(groups.begin(), groups.end(), [](const auto& g) { return g.empty(); }), groups.end());
    }
  }
  cancel_ = nullptr;
  enabled_ = nullptr;
}

// --- CloseWatcher (HTML §6.7.1.3) -----------------------------------------------------------------------------------

RefPtr<CloseWatcher> CloseWatcher::create(dom::ExecutionContext& context, const CloseWatcherOptions& options, ExceptionState& es) {
  dom::Document* document = context.responsibleDocument();
  if (!document || !fullyActive(*document)) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The document is not fully active.");
    return nullptr;
  }
  RefPtr<CloseWatcher> watcher = adoptRef(new CloseWatcher());
  CloseWatcher* raw = watcher.get();
  watcher->watcher_ = InternalCloseWatcher::establish(
      *document,
      [raw](bool canPreventClose) {
        RefPtr<CloseWatcher> keep(raw);
        RefPtr<dom::Event> event = dom::Event::create(AtomicString("cancel"), false, canPreventClose);
        return raw->dispatchEvent(*event);
      },
      [raw] {
        RefPtr<CloseWatcher> keep(raw);
        raw->dispatchSimpleEvent(AtomicString("close"));
      },
      nullptr);
  if (options.signal) {
    if (options.signal->aborted()) {
      watcher->watcher_->destroy();
    } else {
      watcher->signal_ = options.signal;
      watcher->abortHandle_ = options.signal->addAlgorithm([raw] {
        if (raw->watcher_) raw->watcher_->destroy();
      });
    }
  }
  return watcher;
}

CloseWatcher::~CloseWatcher() {
  if (watcher_) watcher_->destroy();
  if (signal_) signal_->removeAlgorithm(abortHandle_);
}

void CloseWatcher::requestClose() {
  if (watcher_) watcher_->requestClose(false);
}

void CloseWatcher::close() {
  if (watcher_) watcher_->close();
}

void CloseWatcher::destroy() {
  if (watcher_) watcher_->destroy();
}

void CloseWatcher::setHandler(RefPtr<dom::EventListener>& slot, const char* type, RefPtr<dom::EventListener> listener) {
  AtomicString eventType(type);
  if (slot) removeEventListener(eventType, *slot, false);
  slot = std::move(listener);
  if (slot) addEventListener(eventType, slot, false);
}

dom::EventListener* CloseWatcher::attributeEventHandler(const AtomicString& type) {
  if (type == "cancel") return oncancel_.get();
  if (type == "close") return onclose_.get();
  return nullptr;
}

}  // namespace web::html
