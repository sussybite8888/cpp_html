// Close requests and close watchers (HTML §6.7.1): the internal close watcher used by dialog and popover, the
// per-Window close watcher manager (groups, allowed number of groups, user activation), "process close watchers"
// for the Escape key, and the CloseWatcher interface.
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "dom/abort_controller.h"
#include "dom/document.h"
#include "dom/event_target.h"

namespace web::html {

// HTML §6.7.1.2 "close watcher": cancel action, close action, is running cancel action, get enabled state.
class InternalCloseWatcher final : public RefCounted<InternalCloseWatcher> {
 public:
  using CancelAction = std::function<bool(bool canPreventClose)>;  // returns "should continue"
  using CloseAction = std::function<void()>;
  using EnabledState = std::function<bool()>;
  // "Establish a close watcher" given the document's Window (its associated Document).
  static RefPtr<InternalCloseWatcher> establish(dom::Document& document, CancelAction cancel, CloseAction close,
                                                EnabledState enabled);
  bool isActive() const;
  // "Request to close"; returns true when the watcher closed (or had nothing to do).
  bool requestClose(bool requireHistoryActionActivation);
  void close();    // "close"
  void destroy();  // "destroy"
  bool isEnabled() const { return !enabled_ || enabled_(); }
  // The Window's associated Document while it (and its manager) are alive.
  dom::Document* document() const;

 private:
  friend class CloseWatcherManager;
  InternalCloseWatcher(dom::Document& document, CancelAction cancel, CloseAction close, EnabledState enabled)
      : document_(&document), cancel_(std::move(cancel)), close_(std::move(close)), enabled_(std::move(enabled)) {}
  dom::Document* document_;              // valid while managerAlive_ (the manager is the document's supplement)
  std::weak_ptr<bool> managerAlive_;
  CancelAction cancel_;
  CloseAction close_;
  EnabledState enabled_;
  bool runningCancel_ = false;
  bool destroyed_ = false;
};

// HTML §6.7.1.1 "close watcher manager", one per Window (a supplement of its associated Document).
class CloseWatcherManager final : public RefCounted<CloseWatcherManager> {
 public:
  static CloseWatcherManager& of(dom::Document& document);
  // "Process close watchers" (a close request, such as the Escape key, from the browser's input handling).
  // Returns whether a close watcher was processed (the key is then consumed).
  bool processCloseWatchers();
  // "Notify the close watcher manager about user activation".
  void notifyUserActivation();
  size_t groupCount() const { return groups_.size(); }
  unsigned allowedNumberOfGroups() const { return allowedGroups_; }
  bool contains(const InternalCloseWatcher& watcher) const;

 private:
  friend class InternalCloseWatcher;
  CloseWatcherManager() = default;
  ~CloseWatcherManager() override { *alive_ = false; }
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::vector<std::vector<RefPtr<InternalCloseWatcher>>> groups_;
  unsigned allowedGroups_ = 1;
  bool nextUserInteractionAllowsNewGroup_ = true;
};

// "Has history-action activation" for a Window (the browser's user activation tracking installs it; without one
// there is never activation, as in headless runs without input).
using HistoryActionActivationQuery = bool (*)(dom::Document&);
void setHistoryActionActivationQuery(HistoryActionActivationQuery query);
// "Consume history-action user activation".
using ConsumeHistoryActionActivation = void (*)(dom::Document&);
void setConsumeHistoryActionActivation(ConsumeHistoryActionActivation consume);

// CloseWatcherOptions (HTML §6.7.1.3).
struct CloseWatcherOptions {
  RefPtr<dom::AbortSignal> signal;
};

// The CloseWatcher interface (HTML §6.7.1.3).
class CloseWatcher final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CloseWatcher> create(dom::ExecutionContext& context, const CloseWatcherOptions& options, ExceptionState& es);
  ~CloseWatcher() override;
  void requestClose();
  void close();
  void destroy();
  dom::EventListener* oncancel() const { return oncancel_.get(); }
  void setOncancel(RefPtr<dom::EventListener> listener) { setHandler(oncancel_, "cancel", std::move(listener)); }
  dom::EventListener* onclose() const { return onclose_.get(); }
  void setOnclose(RefPtr<dom::EventListener> listener) { setHandler(onclose_, "close", std::move(listener)); }
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return watcher_ && watcher_->isActive(); }
  InternalCloseWatcher* internal() const { return watcher_.get(); }

 private:
  CloseWatcher() = default;
  void setHandler(RefPtr<dom::EventListener>& slot, const char* type, RefPtr<dom::EventListener> listener);
  RefPtr<InternalCloseWatcher> watcher_;
  RefPtr<dom::AbortSignal> signal_;
  size_t abortHandle_ = 0;
  RefPtr<dom::EventListener> oncancel_, onclose_;
};

}  // namespace web::html
