// HTML §7.4 navigation and §7.5 document loading. Owner: browser-navigation.
#include "browser/navigation/frame_loader.h"

#include <vector>

#include "browser/frame.h"
#include "browser/navigation/cross_origin_access.h"
#include "browser/navigation/location.h"
#include "browser/navigation/navigation_policy.h"
#include "browser/page.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/metadata/html_metadata_elements.h"
#include "html/frame_owner.h"
#include "html/parser/html_parser.h"
#include "html/xml/xml_parser.h"
#include "js/realm.h"
#include "js/script/script_host.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "webapi/performance/resource_timing.h"

namespace web::browser {

namespace {

bool isAboutBlank(const url::URL& u) { return u.scheme() == "about" && u.pathname() == "blank"; }
bool isAboutSrcdoc(const url::URL& u) { return u.scheme() == "about" && u.pathname() == "srcdoc"; }

// A document's URL can change without its origin changing (pushState, a fragment), which Document::setURL would recompute.
void setDocumentURL(dom::Document& document, const url::URL& u) {
  std::string origin = document.origin();
  document.setURL(u);
  document.setOrigin(origin);
}

// Fetch §4.1 "determine request's referrer" under Chrome's default policy (strict-origin-when-cross-origin), for document.referrer.
String documentReferrer(const url::URL& referrer, loader::ReferrerPolicy policy, const url::URL& target) {
  if (!referrer.isValid() || !referrer.isHttpFamily() || policy == loader::ReferrerPolicy::NoReferrer) return String::emptyString();
  if (referrer.isSameOrigin(target)) {
    url::URL stripped = referrer.withoutFragment();
    stripped.setUsername(StringView());
    stripped.setPassword(StringView());
    return String::fromUtf8(stripped.serialize());
  }
  if (referrer.scheme() == "https" && target.scheme() != "https") return String::emptyString();
  return String::fromUtf8(referrer.origin() + "/");
}

// The refresh the meta element acted on: the first valid one in the document.
std::optional<html::RefreshDirective> declarativeRefreshOf(dom::Document& document) {
  static const dom::QualifiedName kEquiv = dom::QualifiedName::attribute(AtomicString("http-equiv"));
  static const dom::QualifiedName kContent = dom::QualifiedName::attribute(AtomicString("content"));
  for (dom::Element* e = dom::ElementTraversal::firstWithin(document); e; e = dom::ElementTraversal::next(*e)) {
    if (!e->isHTMLElement() || e->localName() != "meta" || !e->getAttribute(kEquiv).equalsIgnoringASCIICase(u"refresh")) continue;
    std::optional<html::RefreshDirective> directive = html::parseRefreshContent(e->getAttribute(kContent).view(), document.url());
    if (directive) return directive;
  }
  return std::nullopt;
}

// ARCHITECTURE.md §13: a declarative refresh with a delay is ignored in headless runs, so that a dump does not depend on when it is
// taken; delay 0 is followed.
bool hasDelayedDeclarativeRefresh(dom::Document& document) {
  std::optional<html::RefreshDirective> directive = declarativeRefreshOf(document);
  return directive && directive->seconds > 0;
}

}  // namespace

namespace {
// Navigation Timing 2 §4.1: domInteractive and domComplete follow the readyState changes; the DOMContentLoaded event is
// bracketed by its first listener (registered here, before any script's) and a task that runs right after it.
void recordNavigationMilestones(dom::Document& document, EventLoop& eventLoop) {
  using Milestone = webapi::PerformanceTimeline::Milestone;
  dom::Document* raw = &document;
  EventLoop* loop = &eventLoop;
  document.addEventListener(AtomicString("readystatechange"),
                            makeRef<dom::NativeEventListener>([raw, loop](dom::Event&) {
                              webapi::PerformanceTimeline& timeline = webapi::PerformanceTimeline::of(*raw);
                              if (raw->readyState() == dom::DocumentReadyState::Interactive) timeline.recordMilestone(Milestone::DOMInteractive, loop->now());
                              else if (raw->readyState() == dom::DocumentReadyState::Complete) timeline.recordMilestone(Milestone::DOMComplete, loop->now());
                            }),
                            dom::AddEventListenerOptions());
  document.addEventListener(AtomicString("DOMContentLoaded"),
                            makeRef<dom::NativeEventListener>([raw, loop](dom::Event&) {
                              webapi::PerformanceTimeline::of(*raw).recordMilestone(Milestone::DOMContentLoadedStart, loop->now());
                              RefPtr<webapi::PerformanceTimeline> timeline(&webapi::PerformanceTimeline::of(*raw));
                              loop->postTask(
                                  TaskSource::DOMManipulation, [timeline, loop] { timeline->recordMilestone(Milestone::DOMContentLoadedEnd, loop->now()); },
                                  &raw->taskGroup());
                            }),
                            dom::AddEventListenerOptions());
}

}  // namespace

FrameLoader::FrameLoader(Frame& frame) : frame_(frame) {}

FrameLoader::~FrameLoader() {
  cancelProvisionalLoad();
  cancelDocumentLoad();
  resetParsers();
}

void FrameLoader::console(int level, const std::string& message) {
  if (frame_.page().client()) frame_.page().client()->consoleMessage(level, String::fromUtf8(message));
}

// --- session history --------------------------------------------------------------------------------------------

SessionHistory& FrameLoader::sessionHistory() {
  FrameLoader& top = topFrame(frame_).loader();
  if (!top.history_) top.history_ = std::make_unique<SessionHistory>();
  return *top.history_;
}

std::string FrameLoader::keyForChild(const String& name) {
  std::string base = name.toUtf8();
  return base + "/" + std::to_string(childKeys_[base]++);
}

// HTML §7.3.1 "create a new child navigable" and "initialize the navigable": the frame's list is the top-level one, or the nested
// history of its parent's current document state. That one already has entries when the parent's document was traversed back to.
void FrameLoader::attachToHistory() {
  if (historyList_) return;
  Frame* parent = frame_.parent();
  SessionHistoryEntry* parentEntry = parent ? parent->loader().currentEntry() : nullptr;
  if (parentEntry) historyList_ = &parentEntry->documentState->nestedHistory(parent->loader().keyForChild(frame_.browsingContextName()));
  else if (parent) historyList_ = makeRef<HistoryList>();
  else historyList_ = &sessionHistory().rootList();
}

void FrameLoader::pushEntry(RefPtr<SessionHistoryEntry> entry) {
  SessionHistory& history = sessionHistory();
  entry->step = history.pushStep();
  historyList_->entries.push_back(entry);
  history.enforceLimit();
}

void FrameLoader::saveScrollPosition() {
  dom::Document* document = frame_.document();
  if (!currentEntry_ || !document) return;
  currentEntry_->url = document->url();  // document.open() may have changed it
  if (!frame_.hasLayoutView()) return;
  if (layout::ScrollableArea* area = frame_.layoutView().scrollableArea()) currentEntry_->scrollPosition = area->scrollOffset();
}

bool FrameLoader::isRestoringChildren() const {
  dom::Document* document = frame_.document();
  return lastCommitKind_ == NavigationRequest::Kind::BackForward && document && !document->loadEventFinished();
}

NavigationRequest FrameLoader::requestForEntry(SessionHistoryEntry& entry, NavigationRequest::Kind kind) {
  NavigationRequest request;
  request.url = entry.url;
  request.kind = kind;
  request.historyEntry = &entry;
  request.replace = true;
  if (DocumentState* state = entry.documentState.get()) {
    request.method = state->method;
    request.body = state->body;
    request.contentType = state->contentType;
    request.referrer = state->referrer;
    request.referrerPolicy = state->referrerPolicy;
    request.initiatorOrigin = state->initiatorOrigin;
    if (state->isSrcdoc) request.srcdoc = state->srcdoc;
  }
  return request;
}

void FrameLoader::reload() {
  if (frame_.isDetached() || !frame_.document()) return;
  saveScrollPosition();
  NavigationRequest request;
  if (currentEntry_) {
    request = requestForEntry(*currentEntry_, NavigationRequest::Kind::Reload);
  } else {
    request.url = frame_.document()->url();
    request.kind = NavigationRequest::Kind::Reload;
  }
  navigate(std::move(request));
}

void FrameLoader::traverseByDelta(int delta) {
  if (frame_.isDetached()) return;
  FrameLoader& top = topFrame(frame_).loader();
  frame_.page().eventLoop().postTask(TaskSource::Navigation, [&top, delta] { top.applyDelta(delta); }, &top.tasks_);
}

bool FrameLoader::canGoBack() { return sessionHistory().stepForDelta(-1).has_value(); }
bool FrameLoader::canGoForward() { return sessionHistory().stepForDelta(1).has_value(); }

void FrameLoader::applyDelta(int delta) {
  SessionHistory& history = sessionHistory();
  std::optional<int> step = history.stepForDelta(delta);
  if (!step) return;
  history.setCurrentStep(*step);
  applyHistoryStep(*step);
}

// §7.4.6.2: each frame goes to its entry at the step. An entry of the current document is a same-document change; another document
// loads, and its frames follow when they are created. Frames of a replaced document stay allocated until a later task, so the
// walk survives what popstate handlers do.
void FrameLoader::applyHistoryStep(int step) {
  if (frame_.isDetached() || !historyList_) return;
  SessionHistoryEntry* target = historyList_->entryAtStep(step);
  if (target && target != currentEntry_.get()) {
    saveScrollPosition();
    if (currentEntry_ && target->documentState == currentEntry_->documentState) {
      activateEntrySameDocument(*target);
    } else {
      navigate(requestForEntry(*target, NavigationRequest::Kind::BackForward));
      return;
    }
  }
  std::vector<Frame*> children;
  for (const auto& child : frame_.children()) children.push_back(child.get());
  for (Frame* child : children) child->loader().applyHistoryStep(step);
}

// §7.4.6.2 "update document for history step application".
void FrameLoader::activateEntrySameDocument(SessionHistoryEntry& entry) {
  RefPtr<dom::Document> document = frame_.document();
  if (!document) return;
  url::URL old = document->url();
  currentEntry_ = &entry;
  setDocumentURL(*document, entry.url);
  firePopState();
  if (frame_.document() != document.get()) return;
  bool restore = entry.scrollRestoration == ScrollRestoration::Auto && entry.scrollPosition;
  processFragment(frame_, entry.scrollRestoration == ScrollRestoration::Auto && !restore);
  if (restore) scrollViewportTo(frame_, entry.scrollPosition->x, entry.scrollPosition->y);
  // Chrome fires hashchange only when nothing else in the URL changed; the standard looks at the fragments alone.
  if (old.fragment() != entry.url.fragment() && old.serialize(true) == entry.url.serialize(true)) queueHashChange(old.toString(), entry.url.toString());
}

void FrameLoader::firePopState() {
  Window* window = frame_.windowIfExists();
  if (!window) return;
  ExceptionState ignored;
  js::ScriptValue state = window->history().state(ignored);
  window->dispatchEvent(*makeRef<dom::PopStateEvent>(AtomicString("popstate"), state.slot(), false));
}

void FrameLoader::queueHashChange(const String& oldURL, const String& newURL) {
  RefPtr<dom::Document> document = frame_.document();
  if (!document) return;
  document->eventLoop().postTask(
      TaskSource::DOMManipulation,
      [document, oldURL, newURL] {
        if (dom::EventTarget* window = document->windowEventTarget())
          window->dispatchEvent(*makeRef<dom::HashChangeEvent>(AtomicString("hashchange"), oldURL, newURL));
      },
      &document->taskGroup());
}

// §7.4.4 "URL and history update steps".
void FrameLoader::updateURLAndHistory(const url::URL& u, RefPtr<js::SerializedScriptValue> state, bool replace) {
  dom::Document* document = frame_.document();
  if (!document || !currentEntry_) return;
  saveScrollPosition();
  RefPtr<SessionHistoryEntry> entry = makeRef<SessionHistoryEntry>();
  entry->url = u;
  entry->documentState = currentEntry_->documentState;
  entry->classicState = std::move(state);
  entry->scrollRestoration = currentEntry_->scrollRestoration;
  if (replace || initialEmpty_) {
    entry->scrollPosition = currentEntry_->scrollPosition;
    historyList_->replaceEntry(currentEntry_.get(), entry);
  } else {
    pushEntry(entry);
  }
  currentEntry_ = entry;
  initialEmpty_ = false;
  setDocumentURL(*document, u);
}

// --- navigate ---------------------------------------------------------------------------------------------------

void FrameLoader::navigate(NavigationRequest request) {
  if (frame_.isDetached()) return;
  RefPtr<dom::Document> document = frame_.document();
  using Kind = NavigationRequest::Kind;
  Frame* source = entryFrame();
  if (request.initiatorOrigin.empty()) {
    dom::Document* initiator = source ? source->document() : frame_.parent() ? frame_.parent()->document() : document.get();
    if (initiator) request.initiatorOrigin = initiator->origin();
  }
  // §7.4.2.2: "If navigable's active document's unload counter is greater than 0, then return."
  if (unloadCounter_ > 0) return;
  if (source) {
    std::string reason = navigationDeniedReason(*source, frame_);
    if (!reason.empty()) {
      console(2, "Unsafe attempt to initiate navigation: " + reason);
      return;
    }
  }
  bool historyLoad = request.kind == Kind::BackForward || request.kind == Kind::Reload;
  request.pageInitiated = !historyLoad && (source || request.referrer.isValid());
  // The meta element asks through Frame::navigate, from a task: a replacing navigation with no script behind it, and the document's own
  // URL as referrer. A frame owner's first navigation looks the same with its parent's URL, which is this URL too when both are
  // about:blank: a blank frame with no refresh in it was asked by its owner.
  bool declarativeRefresh = !historyLoad && request.replace && !source && request.kind == Kind::Normal && document && request.referrer == document->url() &&
                            !(initialEmpty_ && frame_.parent() && !declarativeRefreshOf(*document));
  // §4.2.5.3 "shared declarative refresh steps": "If urlRecord's scheme is javascript, then return."
  if (declarativeRefresh && request.url.scheme() == "javascript") return;
  if (declarativeRefresh && document && !initialEmpty_) {
    bool blocked = sandboxFlags_ & html::kSandboxAutomaticFeatures;
    if (blocked || (frame_.page().settings().headless && hasDelayedDeclarativeRefresh(*document))) return;
  }
  // A frame created while its parent traverses: it shows its entry from the parent's document state, not its src.
  if (!historyLoad && initialEmpty_ && frame_.parent() && frame_.parent()->loader().isRestoringChildren() && historyList_) {
    SessionHistoryEntry* entry = historyList_->entryAtStep(sessionHistory().currentStep());
    if (entry && entry != currentEntry_.get()) {
      request = requestForEntry(*entry, Kind::BackForward);
      historyLoad = true;
    }
  }
  bool isSrcdoc = request.kind == Kind::Srcdoc || (request.historyEntry && request.historyEntry->documentState && request.historyEntry->documentState->isSrcdoc);
  if (!isSrcdoc) {
    if (!request.url.isValid()) return;
    if (request.url.scheme() == "javascript") {
      navigateToJavascriptURL(std::move(request));
      return;
    }
  }
  if (!historyLoad && !isSrcdoc) {
    bool sameURL = document && !request.body && request.url == document->url();
    // §7.4.2.2 step: a URL that differs only in its fragment is a fragment navigation, done here and now.
    if (document && !request.body && request.url.fragment() && request.url.serialize(true) == document->url().serialize(true)) {
      navigateToFragment(request.url, request.replace || sameURL);
      return;
    }
    // Blink: about:srcdoc is only for srcdoc frames; script may not put a data: URL at the top level; and a web page may not reach a file.
    std::string blocked;
    if (isAboutSrcdoc(request.url)) blocked = "Not allowed to load local resource: about:srcdoc";
    else if (request.pageInitiated && !frame_.parent() && request.url.isDataURL()) blocked = "Not allowed to navigate top frame to data URL";
    else if (request.pageInitiated && request.url.isFileURL() && request.referrer.isHttpFamily()) blocked = "Not allowed to load local resource: " + request.url.serialize();
    if (!blocked.empty()) {
      console(2, blocked);
      finishWithoutDocument(true);
      return;
    }
    if (sameURL) request.replace = true;
  }
  ++navigationId_;
  plannedSubmission_ = 0;  // Blink: a navigation that starts takes a waiting form submission's place
  navigating_ = true;
  uint64_t id = navigationId_;
  frame_.page().eventLoop().postTask(
      TaskSource::Navigation, [this, request = std::move(request), id]() mutable { beginNavigation(std::move(request), id); }, &tasks_);
}

// §7.4.2.3.3 "navigate to a fragment": a new entry for the same document, then popstate (Chrome and the standard fire it here, with a
// null state), the scroll, and hashchange in a task.
void FrameLoader::navigateToFragment(const url::URL& u, bool replace) {
  RefPtr<dom::Document> document = frame_.document();
  if (!document || !currentEntry_) return;
  url::URL old = document->url();
  saveScrollPosition();
  RefPtr<SessionHistoryEntry> entry = makeRef<SessionHistoryEntry>();
  entry->url = u;
  entry->documentState = currentEntry_->documentState;
  entry->scrollRestoration = currentEntry_->scrollRestoration;
  if (replace || initialEmpty_) historyList_->replaceEntry(currentEntry_.get(), entry);
  else pushEntry(entry);
  currentEntry_ = entry;
  setDocumentURL(*document, u);
  firePopState();
  if (frame_.document() != document.get()) return;
  processFragment(frame_, true);
  if (old.fragment() != u.fragment()) queueHashChange(old.toString(), u.toString());
}

// §7.4.2.3.2 "navigate to a javascript: URL" and "evaluate a javascript: URL": in a task, in the target's realm, for an initiator
// same origin-domain with the target. A string result becomes the document (replacing the entry, keeping URL and origin); anything
// else leaves it, and a frame that was waiting on it counts as loaded.
void FrameLoader::navigateToJavascriptURL(NavigationRequest request) {
  RefPtr<dom::Document> document = frame_.document();
  if (!document) return;
  Frame* source = entryFrame();
  if (source && !source->isSameOrigin(frame_)) return;
  String script = request.url.toString();
  document->eventLoop().postTask(
      TaskSource::Navigation,
      [this, document, script] {
        if (frame_.document() != document.get() || frame_.isDetached()) return;
        std::optional<String> result;
        if (document->scriptingEnabled() && document->scriptHost()) result = document->scriptHost()->runJavascriptUrl(*document, script);
        if (frame_.document() != document.get() || frame_.isDetached()) return;
        if (!result) {
          finishWithoutDocument(true);
          return;
        }
        NavigationRequest commit;
        commit.url = document->url();
        commit.replace = true;
        commit.kind = NavigationRequest::Kind::JavascriptURL;
        commit.initiatorOrigin = document->origin();
        commit.inheritOrigin = true;
        cancelProvisionalLoad();
        ++navigationId_;
        pending_ = std::move(commit);
        commitFromString(*result, document->url());
      },
      &document->taskGroup());
}

void FrameLoader::beginNavigation(NavigationRequest request, uint64_t id) {
  if (id != navigationId_ || frame_.isDetached()) return;
  promptToUnload();
  if (id != navigationId_ || frame_.isDetached()) return;
  cancelProvisionalLoad();
  navigating_ = true;
  failed_ = false;
  lastError_.clear();
  pending_ = std::move(request);
  bool isSrcdoc = pending_.kind == NavigationRequest::Kind::Srcdoc || (pending_.historyEntry && pending_.historyEntry->documentState && pending_.historyEntry->documentState->isSrcdoc);
  if (isSrcdoc) {
    pending_.url = url::URL::parse(std::string_view("about:srcdoc"));
    commitFromString(pending_.srcdoc, pending_.url);
    return;
  }
  if (isAboutBlank(pending_.url)) {
    commitFromString(String::emptyString(), pending_.url);
    return;
  }
  loader::ResourceRequest r;
  r.url = pending_.url;
  r.method = pending_.method;
  r.body = pending_.body;
  r.bodyContentType = pending_.contentType;
  r.type = frame_.parent() ? loader::ResourceType::Frame : loader::ResourceType::MainDocument;
  r.mode = loader::RequestMode::Navigate;
  r.credentials = loader::CredentialsMode::Include;
  r.isTopLevelNavigation = frame_.parent() == nullptr;
  r.referrer = pending_.referrer;
  r.referrerPolicy = pending_.referrerPolicy;
  r.origin = pending_.initiatorOrigin;
  if (pending_.kind == NavigationRequest::Kind::Reload) r.cache = loader::CacheMode::NoCache;
  provisional_ = frame_.page().fetcher().fetch(r, this);
}

void FrameLoader::loadHTMLString(const String& html, const url::URL& u) {
  cancelProvisionalLoad();
  ++navigationId_;
  failed_ = false;
  NavigationRequest request;
  request.url = u;
  request.replace = initialEmpty_;
  pending_ = std::move(request);
  commitFromString(html, u);
}

void FrameLoader::ensureCrossOriginAccess() {
  js::Realm* realm = frame_.realm();
  if (!realm || realm->serial() == crossOriginAccessRealm_) return;
  crossOriginAccessRealm_ = realm->serial();
  installCrossOriginAccess(*realm);
}

void FrameLoader::loadInitialEmptyDocument() {
  if (Frame* parent = frame_.parent()) parent->loader().ensureCrossOriginAccess();
  url::URL blank = url::URL::parse(std::string_view("about:blank"));
  attachToHistory();
  NavigationRequest request;
  request.url = blank;
  pending_ = std::move(request);
  if (Frame* parent = frame_.parent(); parent && parent->document()) pending_.initiatorOrigin = parent->document()->origin();
  RefPtr<SessionHistoryEntry> entry = makeRef<SessionHistoryEntry>();
  entry->url = blank;
  entry->documentState = makeRef<DocumentState>();
  entry->documentState->initiatorOrigin = pending_.initiatorOrigin;
  if (historyList_->entries.empty()) {
    historyList_->entries.push_back(entry);
  } else {
    // A frame coming back with its parent's document: the list keeps its entries until navigate() picks one.
    entry->step = sessionHistory().currentStep();
  }
  currentEntry_ = entry;
  initialEmpty_ = true;
  commitDocument(blank, DocumentKind::HTML, "text/html", "UTF-8", false);
  // §7.3.1 "append an html element, a head and a body": complete at once, in quirks mode, with no parser and no load event to see.
  RefPtr<dom::Document> document = frame_.document();
  document->setMode(dom::DocumentMode::Quirks);
  // §7.5.1 "create and initialize a Document": the creator's URL is the initial document's referrer.
  if (Frame* parent = frame_.parent(); parent && parent->document()) document->setReferrer(documentReferrer(parent->document()->url(), loader::ReferrerPolicy::Default, parent->document()->url()));
  auto element = [&](const char* name) { return document->createElement(dom::QualifiedName::html(AtomicString(name)), false, AtomicString::null(), true); };
  RefPtr<dom::Element> root = element("html");
  ExceptionState ignored;
  root->appendChild(*element("head"), ignored);
  root->appendChild(*element("body"), ignored);
  document->appendChild(*root, ignored);
  document->setParsing(false);
  document->setReadyState(dom::DocumentReadyState::Complete);
  document->setLoadEventFinished(true);
  navigating_ = false;
}

// HTML §8.4.1 "document open steps", the part html::documentOpen leaves out. Whatever URL the document takes, its origin stays (the
// parser's Document::setURL recomputes it); the entry document lends its URL; the navigation under way and the document's own response
// end (Blink's CancelClientNavigation), and the document is no longer the initial one.
void FrameLoader::didOpenDocument(dom::Document& document, const std::string& origin, dom::Document* entry) {
  if (frame_.document() != &document) return;
  document.setOrigin(origin);
  // An opaque origin stays as about:blank: Frame::isSameOrigin tells two of them apart by walking up from about: URLs (contract request
  // to browser-core), so a file: URL here would lose the parent. Chrome takes the URL there too.
  if (entry && entry != &document && entry->origin() == origin && origin != "null") setDocumentURL(document, entry->url().withoutFragment());
  if (currentEntry_) currentEntry_->url = document.url();
  ++navigationId_;
  ++loadEventGeneration_;
  plannedSubmission_ = 0;
  navigating_ = false;
  cancelProvisionalLoad();
  if (documentLoad_) {
    cancelDocumentLoad();
    parserStopped_ = true;
  }
  kind_ = DocumentKind::HTML;
  initialEmpty_ = false;
  committedRealDocument_ = true;
  armForDocumentOpen(document);
}

// §13.2.7 "the end" runs again for an opened document, in close() itself unless a subresource holds it back. Chrome's rule (Blink's
// Document::open keeps load_event_progress_ while the load event runs): opening a document whose load event is running completes it
// without another one. A finished document only counts as loading again from close() on, because a page that never calls close() has
// nothing to wait for.
void FrameLoader::armForDocumentOpen(dom::Document& document) {
  bool fireLoad = !loadEventRunning_;
  dom::Document* raw = &document;
  if (fireLoad) {
    document.addEventListener(AtomicString("DOMContentLoaded"),
                              makeRef<dom::NativeEventListener>([this, raw, alive = std::weak_ptr<bool>(alive_)](dom::Event&) {
                                if (!alive.expired() && frame_.document() == raw) raw->setLoadEventFinished(false);
                              }),
                              dom::AddEventListenerOptions());
  }
  document.setDocumentHasLoadEventPending([this, raw, fireLoad] {
    if (frame_.document() != raw) return;
    if (fireLoad) runLoadEventSteps(raw);
    else raw->setReadyState(dom::DocumentReadyState::Complete);
  });
}

// --- plans for forms ------------------------------------------------------------------------------------------------

// HTML §4.10.21.3 "submit": the form's request, navigating the chosen navigable from a task.
void FrameLoader::submitForm(html::FormSubmission submission) {
  if (submission.method == html::FormSubmission::Method::Dialog || frame_.isDetached()) return;
  if (sandboxFlags_ & html::kSandboxForms) {
    console(2, "Blocked form submission to '" + submission.action.serialize() + "' because the form's frame is sandboxed and the 'allow-forms' permission is not set.");
    return;
  }
  NavigationRequest request;
  request.url = submission.action;
  request.kind = NavigationRequest::Kind::FormSubmission;
  request.replace = submission.replace;
  request.target = submission.target;
  request.referrerPolicy = submission.referrerPolicy;
  if (dom::Document* document = frame_.document()) {
    request.referrer = document->url();
    request.initiatorOrigin = document->origin();
  }
  if (submission.method == html::FormSubmission::Method::Post) {
    request.method = "POST";
    request.body = submission.body;
    request.contentType = submission.contentType;
  }
  Frame* target = frame_.findFrameForTarget(submission.target);
  if (!target) {  // ARCHITECTURE.md §13: a new window is the client's business, and only a GET can be handed to it
    if (submission.method == html::FormSubmission::Method::Get && frame_.page().client()) frame_.page().client()->openNewWindow(submission.action);
    return;
  }
  std::string reason = navigationDeniedReason(frame_, *target);
  if (!reason.empty()) {
    console(2, "Unsafe attempt to initiate navigation: " + reason);
    return;
  }
  // §4.10.21.3: "If form document equals targetNavigable's active document, and form document has not yet completely loaded, replace."
  if (target == &frame_ && frame_.document() && !frame_.document()->loadEventFinished()) request.replace = true;
  target->loader().planFormNavigation(std::move(request));
}

void FrameLoader::planFormNavigation(NavigationRequest request) {
  uint64_t id = ++submissionCounter_;
  plannedSubmission_ = id;
  navigating_ = true;
  frame_.page().eventLoop().postTask(
      TaskSource::DOMManipulation,
      [this, request = std::move(request), id]() mutable {
        if (plannedSubmission_ != id || frame_.isDetached()) return;
        plannedSubmission_ = 0;
        navigating_ = false;
        navigate(std::move(request));
      },
      &tasks_);
}

// --- unloading ------------------------------------------------------------------------------------------------------

template <typename Fn>
void FrameLoader::forEachFrameInTree(const Fn& fn) {
  std::vector<Frame*> frames{&frame_};
  for (size_t i = 0; i < frames.size(); ++i)
    for (const auto& child : frames[i]->children()) frames.push_back(child.get());
  for (Frame* frame : frames)
    if (!frame->isDetached()) fn(frame->loader());
}

// A document's unload counter counts while it unloads and while the frames inside it do (Blink's FrameLoader::DetachDocument: "must be
// incremented both when unloading itself and when unloading its descendants"), but only up to the frame that is going away: what is
// around it stays open, and a frame further in that has not started yet is not unloading (tests/probes/browser-navigation, openDuringUnload).
template <typename Fn>
void FrameLoader::forEachUnloadingFrame(const Fn& fn) {
  forEachFrameInTree([&](FrameLoader& loader) {
    std::vector<FrameLoader*> held;
    for (Frame* frame = &loader.frame_; frame; frame = frame == &frame_ ? nullptr : frame->parent()) held.push_back(&frame->loader());
    for (FrameLoader* each : held) ++each->unloadCounter_;
    fn(loader);
    for (FrameLoader* each : held) --each->unloadCounter_;
  });
}

// §7.4.2.4 "prompt to unload": the event runs for the document and its descendants; nothing here can ask the user.
void FrameLoader::promptToUnload() {
  forEachUnloadingFrame([](FrameLoader& loader) {
    if (Window* window = loader.frame_.windowIfExists()) window->dispatchEvent(*makeRef<dom::BeforeUnloadEvent>(AtomicString("beforeunload")));
  });
}

// §7.4.2.4 "unload a document".
void FrameLoader::unloadDocument() {
  RefPtr<dom::Document> document = frame_.document();
  RefPtr<Window> window = frame_.windowIfExists();
  if (!document || !window) return;
  window->dispatchEvent(*makeRef<dom::PageTransitionEvent>(AtomicString("pagehide"), false));
  document->setVisible(false);
  window->dispatchEvent(*dom::Event::create(AtomicString("unload")));
}

// --- response handling ------------------------------------------------------------------------------------------------

void FrameLoader::responseReceived(loader::Resource& resource, const loader::ResourceResponse& response) {
  if (&resource != provisional_.get()) return;
  RefPtr<loader::Resource> keep = provisional_;
  DocumentKind kind = documentKindForMIMEType(response.mimeType);
  // §7.4.2.3.1: 204 and 205 keep the current document. Chrome hands an attachment or a type it cannot show to the download manager.
  std::optional<std::string> disposition = response.headers.get("content-disposition");
  bool attachment = disposition && disposition->size() >= 10 && String::fromUtf8(disposition->substr(0, 10)).equalsIgnoringASCIICase(u"attachment");
  if (response.status == 204 || response.status == 205 || kind == DocumentKind::None || attachment) {
    if (response.status != 204 && response.status != 205) console(1, "Resource interpreted as Document but transferred with MIME type " + response.mimeType + ": \"" + response.url.serialize() + "\".");
    cancelProvisionalLoad();
    navigating_ = false;
    finishWithoutDocument(false);
    return;
  }
  url::URL u = response.url.isValid() ? response.url : pending_.url;
  // Fetch §4.4 "HTTP-redirect fetch": a redirect target without a fragment keeps the request's.
  if (!u.fragment() && pending_.url.fragment()) u = url::URL::parse(std::string_view(u.serialize() + "#" + *pending_.url.fragment()));
  if (!prepareCommit(u)) return;
  cancelDocumentLoad();
  documentLoad_ = provisional_;
  provisional_ = nullptr;
  const std::string& mime = response.mimeType;
  commitDocument(u, kind, mime.empty() ? std::string("text/html") : mime, response.charset);
  // Navigation Timing 2: the document's navigation entry, from the fetch that produced it.
  if (frame_.document()) {
    using Kind = NavigationRequest::Kind;
    webapi::recordNavigationFetch(*frame_.document(), *documentLoad_,
                                  pending_.kind == Kind::Reload ? webapi::NavigationTimingType::Reload
                                  : pending_.kind == Kind::BackForward ? webapi::NavigationTimingType::BackForward
                                                                       : webapi::NavigationTimingType::Navigate);
  }
  navigating_ = false;
  if (std::optional<std::string> refresh = response.headers.get("refresh")) applyRefreshHeader(*refresh);
  if (kind == DocumentKind::Image || kind == DocumentKind::Media) {
    // The document's own element fetches the resource; this response has nothing left to say.
    htmlParser_->append(kind == DocumentKind::Image ? imageDocumentMarkup(u, !frame_.parent()).view() : mediaDocumentMarkup(u, mime).view());
    finishParsing();
    frame_.page().eventLoop().postTask(TaskSource::Navigation, [this] { cancelDocumentLoad(); }, &tasks_);
  }
}

void FrameLoader::dataReceived(loader::Resource& resource, ByteSpan chunk) {
  if (&resource != documentLoad_.get() || failed_ || parserStopped_) return;
  switch (kind_) {
    case DocumentKind::HTML:
      if (htmlParser_) htmlParser_->appendBytes(chunk);
      break;
    case DocumentKind::XML:
      if (xmlParser_) xmlParser_->appendBytes(chunk);
      break;
    case DocumentKind::Text:
    case DocumentKind::JSON:
      appendText(chunk, false);
      break;
    default:
      break;
  }
}

// Blink's TextDocumentParser: the response's characters inside the <pre>. The charset is the response's, else UTF-8 when the first
// chunk is valid UTF-8, else windows-1252 (Chrome's detector, ARCHITECTURE.md §12).
void FrameLoader::appendText(ByteSpan chunk, bool final) {
  if (!htmlParser_) return;
  if (!textDecoder_) {
    std::optional<encoding::EncodingId> id = textCharset_.empty() ? std::nullopt : encoding::encodingForLabel(std::string_view(textCharset_));
    // Encoding §4.1 "BOM sniff" outranks the label.
    if (chunk.size() >= 2 && chunk[0] == 0xFE && chunk[1] == 0xFF) id = encoding::EncodingId::Utf16be;
    else if (chunk.size() >= 2 && chunk[0] == 0xFF && chunk[1] == 0xFE) id = encoding::EncodingId::Utf16le;
    else if (chunk.size() >= 3 && chunk[0] == 0xEF && chunk[1] == 0xBB && chunk[2] == 0xBF) id = encoding::EncodingId::Utf8;
    if (!id) {
      encoding::TextDecoder probe(encoding::EncodingId::Utf8, encoding::TextDecoder::ErrorMode::Fatal);
      StringBuilder ignored;
      id = probe.decode(chunk, ignored, true) ? encoding::EncodingId::Utf8 : encoding::EncodingId::Windows1252;
    }
    textDecoder_ = std::make_unique<encoding::TextDecoder>(*id);
    if (frame_.document()) frame_.document()->setCharacterSet(String::fromUtf8(encoding::encodingName(*id)));
  }
  StringBuilder decoded;
  textDecoder_->decode(chunk, decoded, !final);
  String text = decoded.releaseString();
  htmlParser_->append(escapeTextForMarkup(text.view()).view());
}

void FrameLoader::loadFinished(loader::Resource& resource) {
  if (&resource != documentLoad_.get()) return;
  if (frame_.document()) webapi::recordNavigationFetch(*frame_.document(), resource, webapi::PerformanceTimeline::of(*frame_.document()).milestones().type);
  documentLoad_ = nullptr;
  finishParsing();
}

void FrameLoader::loadFailed(loader::Resource& resource, loader::LoadError) {
  if (&resource == documentLoad_.get()) {  // the body broke off: what arrived stays, as in Chrome
    documentLoad_ = nullptr;
    finishParsing();
    return;
  }
  if (&resource != provisional_.get()) return;
  std::string message = "cannot load " + resource.request().url.serialize();
  provisional_ = nullptr;
  fail(message);
}

// Only a load the embedder asked for can fail the page: a page's own navigation that goes nowhere (mailto:, an unknown scheme, an
// unreachable host) leaves the document it started from. Chrome would show an error page for an unreachable host (ARCHITECTURE.md §13
// has none); a real browser hands the other schemes to the system.
void FrameLoader::fail(const std::string& message) {
  navigating_ = false;
  failed_ = !pending_.pageInitiated || !committedRealDocument_;
  lastError_ = message;
  console(2, message);
  finishWithoutDocument(true);
}

void FrameLoader::finishWithoutDocument(bool fireOwnerLoad) {
  Frame* parent = frame_.parent();
  html::HTMLFrameOwnerElement* owner = frame_.owner();
  if (!parent || !owner || frame_.isDetached()) return;
  dom::Document* parentDocument = parent->document();
  if (parentDocument && !parentDocument->loadEventFinished()) {
    frame_.didFireLoadEvent();  // its `load` at the owner cannot be told apart from releasing the parent (contract request)
  } else if (fireOwnerLoad) {
    RefPtr<html::HTMLFrameOwnerElement> keep(owner);
    keep->contentFrameLoaded();
  }
}

void FrameLoader::applyRefreshHeader(const std::string& value) {
  RefPtr<dom::Document> document = frame_.document();
  if (!document || (sandboxFlags_ & html::kSandboxAutomaticFeatures)) return;
  String text = String::fromUtf8(value);
  std::optional<html::RefreshDirective> directive = html::parseRefreshContent(text.view(), document->url());
  if (!directive || directive->url.scheme() == "javascript" || (directive->seconds > 0 && frame_.page().settings().headless)) return;
  url::URL target = directive->url;
  document->eventLoop().postDelayedTask(
      TaskSource::DOMManipulation, directive->seconds,
      [this, target, document] {
        if (frame_.document() != document.get()) return;
        NavigationRequest request;
        request.url = target;
        request.replace = true;
        request.referrer = document->url();
        navigate(std::move(request));
      },
      &document->taskGroup());
}

// --- commit -----------------------------------------------------------------------------------------------------------

// §7.4.2.3.3 "finalize a cross-document navigation" up to the new document: the old one is unloaded first, its frames after it.
bool FrameLoader::prepareCommit(const url::URL& u) {
  saveScrollPosition();
  uint64_t id = navigationId_;
  forEachUnloadingFrame([](FrameLoader& loader) { loader.unloadDocument(); });
  if (frame_.isDetached() || id != navigationId_) return false;
  updateHistoryForCommit(u);
  return true;
}

void FrameLoader::updateHistoryForCommit(const url::URL& u) {
  using Kind = NavigationRequest::Kind;
  attachToHistory();
  lastCommitKind_ = pending_.kind;
  // Chrome keeps a frame's entry "initial" until something other than about:blank commits in it, so the first real document replaces.
  bool wasInitial = initialEmpty_ || (frame_.parent() && !committedRealDocument_);
  initialEmpty_ = false;
  if (!isAboutBlank(u)) committedRealDocument_ = true;
  bool traversal = pending_.kind == Kind::BackForward || pending_.kind == Kind::Reload;
  historyLoad_ = traversal;
  if (traversal && pending_.historyEntry) {
    currentEntry_ = pending_.historyEntry;
    currentEntry_->url = u;
    // Chrome starts a reloaded page's frames from their src again; only a traversal brings back what they navigated to. Their old
    // lists stay under a name no new frame asks for, because their steps still count in history.length.
    if (pending_.kind == Kind::Reload && currentEntry_->documentState)
      for (const auto& nested : currentEntry_->documentState->nestedHistories) nested->key.insert(0, "reloaded/");
    restoreScrollPending_ = currentEntry_->scrollRestoration == ScrollRestoration::Auto && currentEntry_->scrollPosition;
    return;
  }
  restoreScrollPending_ = false;
  RefPtr<DocumentState> state = makeRef<DocumentState>();
  state->method = pending_.method;
  state->body = pending_.body;
  state->contentType = pending_.contentType;
  state->referrer = pending_.referrer;
  state->referrerPolicy = pending_.referrerPolicy;
  state->initiatorOrigin = pending_.initiatorOrigin;
  state->isSrcdoc = pending_.kind == Kind::Srcdoc;
  state->srcdoc = pending_.srcdoc;
  RefPtr<SessionHistoryEntry> entry = makeRef<SessionHistoryEntry>();
  entry->url = u;
  entry->documentState = std::move(state);
  if (pending_.replace || wasInitial || !currentEntry_) {
    entry->step = currentEntry_ ? currentEntry_->step : 0;
    historyList_->replaceEntry(currentEntry_.get(), entry);
  } else {
    pushEntry(entry);
  }
  currentEntry_ = entry;
}

void FrameLoader::commitFromString(const String& html, const url::URL& u) {
  if (!prepareCommit(u)) return;
  cancelDocumentLoad();
  commitDocument(u, DocumentKind::HTML, "text/html", "UTF-8");
  if (htmlParser_) {
    htmlParser_->append(html.view());
    finishParsing();
  }
  navigating_ = false;
}

// HTML §7.5.1 "create and initialize a Document object", then the parser for the response type.
void FrameLoader::commitDocument(const url::URL& u, DocumentKind kind, const std::string& mimeType, const std::string& charset, bool withParser) {
  resetParsers();
  textDecoder_.reset();
  textCharset_ = charset;
  parserStopped_ = false;
  childKeys_.clear();
  Frame* parent = frame_.parent();
  dom::Document* parentDocument = parent ? parent->document() : nullptr;
  // HTML §7.6: the document's sandboxing flags come from its container and, through it, everything above.
  sandboxFlags_ = (frame_.owner() ? frame_.owner()->sandboxingFlags() : 0) | (parent ? parent->loader().sandboxFlags() : 0);
  dom::Document::Init init;
  init.url = u;
  init.type = kind == DocumentKind::XML ? dom::DocumentType_::XML : dom::DocumentType_::HTML;
  init.contentType = mimeType;
  init.host = &frame_;
  init.inertScripting = sandboxFlags_ & html::kSandboxScripts;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  // §7.5.1: about:blank and about:srcdoc take their initiator's origin, and a parent's base URL stands in for theirs.
  bool aboutDocument = isAboutBlank(u) || isAboutSrcdoc(u);
  if ((aboutDocument || pending_.inheritOrigin) && !pending_.initiatorOrigin.empty()) doc->setOrigin(pending_.initiatorOrigin);
  if (aboutDocument && parentDocument && parentDocument->baseURL().isValid()) doc->setBaseElementURL(parentDocument->baseURL());
  if (sandboxFlags_ & html::kSandboxOrigin) doc->setOrigin("null");
  doc->setReferrer(documentReferrer(pending_.referrer, pending_.referrerPolicy, u));
  kind_ = kind;
  committed_ = true;
  frame_.installDocument(doc);
  if (js::Realm* realm = frame_.realm()) installDocumentOpenSteps(*realm);
  if (parent) ensureCrossOriginAccess();
  dom::Document* raw = doc.get();
  recordNavigationMilestones(*raw, frame_.page().eventLoop());
  doc->setDocumentHasLoadEventPending([this, raw] {
    if (frame_.document() == raw) scheduleLoadEventSteps();
  });
  // §7.4.6.3: the fragment (or the old position) applies once the document has parsed, and again when it has loaded.
  if (u.fragment() || historyLoad_) {
    // The listener outlives this loader on a document script still holds, hence the flag.
    doc->addEventListener(AtomicString("DOMContentLoaded"),
                          makeRef<dom::NativeEventListener>([this, raw, alive = std::weak_ptr<bool>(alive_)](dom::Event&) {
                            if (alive.expired() || frame_.document() != raw) return;
                            frame_.page().eventLoop().postTask(
                                TaskSource::DOMManipulation,
                                [this, raw] {
                                  if (frame_.document() == raw) applyInitialScroll();
                                },
                                &tasks_);
                          }),
                          dom::AddEventListenerOptions());
  }
  if (!withParser) return;
  bool scripting = doc->scriptingEnabled();
  if (kind == DocumentKind::XML) {
    html::XMLDocumentParser::Options options;
    options.scriptingEnabled = scripting;
    xmlParser_ = std::make_unique<html::XMLDocumentParser>(*doc, options);
    return;
  }
  html::HTMLDocumentParser::Options options;
  options.scriptingEnabled = scripting;
  // A document with no doctype of its own in the markup Chrome synthesizes is in no-quirks mode all the same, which is what the initial
  // insertion mode does for a srcdoc document (§13.2.6.4.1).
  options.isSrcdoc = isAboutSrcdoc(u) || kind != DocumentKind::HTML;
  options.timeBudget = 0.01;  // docs/design/browser.md §4: parser tasks yield every ~10 ms
  if (!charset.empty()) options.transportEncoding = encoding::encodingForLabel(std::string_view(charset));
  // §13.2.3.2 step 6: a same-origin parent's encoding, as a tentative guess.
  if (parentDocument && parent->isSameOrigin(frame_)) options.parentEncoding = encoding::encodingForLabel(parentDocument->characterSet().view());
  htmlParser_ = std::make_unique<html::HTMLDocumentParser>(*doc, options);
  if (kind == DocumentKind::Text || kind == DocumentKind::JSON) htmlParser_->append(textDocumentPrefix(kind).view());
}

void FrameLoader::resetParsers() {
  htmlParser_.reset();
  xmlParser_.reset();
}

void FrameLoader::finishParsing() {
  if (parserStopped_) return;
  if (kind_ == DocumentKind::Text || kind_ == DocumentKind::JSON) {
    appendText(ByteSpan(), true);
    if (htmlParser_) htmlParser_->append(textDocumentSuffix(kind_).view());
  }
  if (htmlParser_ && !htmlParser_->isFinished()) htmlParser_->finish();
  if (xmlParser_ && !xmlParser_->isFinished()) xmlParser_->finish();
}

bool FrameLoader::isLoading() const {
  if (navigating_) return true;
  dom::Document* doc = frame_.document();
  return committed_ && doc && !doc->loadEventFinished() && !failed_;
}

// --- load event -------------------------------------------------------------------------------------------------------

void FrameLoader::scheduleLoadEventSteps() {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc) return;
  frame_.page().eventLoop().postTask(
      TaskSource::DOMManipulation,
      [this, doc, generation = loadEventGeneration_] {
        if (generation == loadEventGeneration_) runLoadEventSteps(doc.get());  // else document.open() has taken over
      },
      &tasks_);
}

void FrameLoader::applyInitialScroll() {
  bool restore = restoreScrollPending_ && currentEntry_ && currentEntry_->scrollPosition;
  bool manual = historyLoad_ && currentEntry_ && currentEntry_->scrollRestoration == ScrollRestoration::Manual;
  processFragment(frame_, !restore && !manual);
  if (restore) scrollViewportTo(frame_, currentEntry_->scrollPosition->x, currentEntry_->scrollPosition->y);
}

// HTML §13.2.7 "the end" steps 10-15.
void FrameLoader::runLoadEventSteps(dom::Document* document) {
  if (!document || frame_.document() != document || document->loadEventFinished() || loadEventRunning_) return;
  RefPtr<dom::Document> keep(document);
  struct Running {
    bool& flag;
    explicit Running(bool& f) : flag(f) { flag = true; }
    ~Running() { flag = false; }
  } running(loadEventRunning_);
  document->setReadyState(dom::DocumentReadyState::Complete);
  if (frame_.document() != document) return;
  if (document->url().fragment() || restoreScrollPending_) applyInitialScroll();
  restoreScrollPending_ = false;
  // Blink's ImageDocument names itself once the image's size is known.
  if (kind_ == DocumentKind::Image) {
    for (dom::Element* e = dom::ElementTraversal::firstWithin(*document); e; e = dom::ElementTraversal::next(*e)) {
      if (e->isHTMLElement() && e->localName() == "img") {
        auto* image = static_cast<html::HTMLImageElement*>(e);
        if (image->naturalWidth() || image->naturalHeight()) document->setTitle(imageDocumentTitle(document->url(), image->naturalWidth(), image->naturalHeight()));
        break;
      }
    }
  }
  RefPtr<dom::EventTarget> window = document->windowEventTarget();
  webapi::PerformanceTimeline::of(*document).recordMilestone(webapi::PerformanceTimeline::Milestone::LoadStart, frame_.page().eventLoop().now());
  if (window) window->dispatchEvent(*dom::Event::create(AtomicString("load")));
  webapi::PerformanceTimeline::of(*document).recordMilestone(webapi::PerformanceTimeline::Milestone::LoadEnd, frame_.page().eventLoop().now());
  // Blink's LocalDOMWindow::DispatchLoadEvent: the owner hears `load` inside the document's load event, so a navigation its handler
  // starts still finds the document not completely loaded (and replaces the entry).
  if (frame_.document() == document) frame_.didFireLoadEvent();
  document->setLoadEventFinished(true);
  if (frame_.document() != document) return;  // a load handler navigated
  if (window) window->dispatchEvent(*makeRef<dom::PageTransitionEvent>(AtomicString("pageshow"), false));
  if (frame_.document() != document) return;
  if (loadCallback_) loadCallback_();
}

// --- stopping ---------------------------------------------------------------------------------------------------------

void FrameLoader::cancelProvisionalLoad() {
  if (!provisional_) return;
  RefPtr<loader::Resource> resource = std::move(provisional_);
  provisional_ = nullptr;
  resource->removeClient(this);
  resource->cancel();
}

void FrameLoader::cancelDocumentLoad() {
  if (!documentLoad_) return;
  RefPtr<loader::Resource> resource = std::move(documentLoad_);
  documentLoad_ = nullptr;
  resource->removeClient(this);
  resource->cancel();
}

void FrameLoader::stopAllLoaders() {
  ++navigationId_;
  plannedSubmission_ = 0;
  navigating_ = false;
  cancelProvisionalLoad();
  cancelDocumentLoad();
  if (frame_.isDetached()) return;
  std::vector<Frame*> children;
  for (const auto& child : frame_.children()) children.push_back(child.get());
  for (Frame* child : children) child->loader().stopAllLoaders();
  abortDocument();
}

// HTML §7.4.2.5 "abort a document", and Blink's Document::CancelParsing: the document is complete with no load event.
void FrameLoader::abortDocument() {
  RefPtr<dom::Document> document = frame_.document();
  if (!document || document->loadEventFinished()) return;
  parserStopped_ = true;
  if (html::HTMLDocumentParser* parser = html::activeParser(*document)) parser->stop();
  document->setDocumentHasLoadEventPending(nullptr);
  document->setParsing(false);
  document->setReadyState(dom::DocumentReadyState::Complete);
  document->setLoadEventFinished(true);
  if (frame_.document() != document.get()) return;
  finishWithoutDocument(false);
  if (loadCallback_) loadCallback_();
}

}  // namespace web::browser
