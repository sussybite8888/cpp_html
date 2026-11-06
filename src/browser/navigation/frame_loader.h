// FrameLoader and NavigationRequest (docs/design/browser.md §4): HTML §7.4 navigation (fragment, javascript:, srcdoc, about:blank,
// fetched documents; history traversal and reload), the session history entries of this frame, §7.5 document creation by MIME type
// with the response streamed into the parser, §7.4.2.4 unloading, and the document's load-event steps (§13.2.7 "the end").
//
// Deviations, each from what the platform here cannot express or from Chrome's own behaviour:
//  - Every document gets a new Window and realm (ARCHITECTURE.md §6.9), so a stale contentWindow behaves as a detached window.
//  - A traversal across documents always loads the document again: there is no back/forward cache (pageshow.persisted is false).
//  - beforeunload never prompts: Chrome asks only after a user activation, and PageClient has no way to ask.
//  - Location navigates under Blink's Frame::CanNavigate as well as the standard's sandbox rules (navigation_policy.h).
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>

#include "base/bytes.h"
#include "base/event_loop.h"
#include "browser/navigation/document_factory.h"
#include "browser/navigation/session_history.h"
#include "encoding/encoding.h"
#include "html/forms/entry_list.h"
#include "loader/resource_loader.h"
#include "url/url.h"

namespace web::dom {
class Document;
}
namespace web::html {
class HTMLDocumentParser;
class XMLDocumentParser;
}  // namespace web::html

namespace web::browser {

class Frame;

struct NavigationRequest {
  url::URL url;
  std::string method = "GET";
  RefPtr<SharedBuffer> body;
  std::string contentType;
  loader::ReferrerPolicy referrerPolicy{};
  url::URL referrer;
  bool replace = false;  // historyHandling "replace"
  String target;
  enum class Kind : uint8_t { Normal, Reload, BackForward, FormSubmission, Fragment, JavascriptURL, Srcdoc } kind{};
  String srcdoc;  // Kind::Srcdoc: the document source
  RefPtr<SessionHistoryEntry> historyEntry;  // Kind::BackForward and Reload: the entry to make active
  std::string initiatorOrigin;  // filled by navigate(): the origin about:blank and about:srcdoc inherit
  bool inheritOrigin = false;   // the document takes initiatorOrigin whatever its URL (a javascript: URL's result)
  bool pageInitiated = false;   // filled by navigate(): script or a document asked for it, not the embedder
};

class FrameLoader final : public loader::ResourceClient {
 public:
  explicit FrameLoader(Frame&);
  ~FrameLoader() override;

  // HTML §7.4.2.2 navigate: fragment navigations run synchronously; javascript: URLs and other navigations start in a task.
  void navigate(NavigationRequest);
  void loadInitialEmptyDocument();  // the initial about:blank document, synchronously
  // Commits a document from an in-memory HTML string (Page::loadHTML).
  void loadHTMLString(const String& html, const url::URL& url);
  // HTML §7.4.2.5 "stop loading" (window.stop): no ongoing navigation, fetches cancelled, the parser aborted. A detached frame's
  // loader only cancels its fetches.
  void stopAllLoaders();
  // Drops the parsers of the current document (before the document is replaced or the frame detaches).
  void resetParsers();
  bool isLoading() const;  // a navigation is in flight or the current document has not fired load
  // HTML §4.10.21.3: the submission navigates its target in a later task, replacing a submission still waiting there.
  void submitForm(html::FormSubmission);
  // After html::documentOpen really opened the active document: `origin` is what it had before, `entry` the entry document.
  void didOpenDocument(dom::Document&, const std::string& origin, dom::Document* entry);
  // §8.4.1 and §8.4.3: open() and an implicit open from write() do nothing while the document unloads.
  bool ignoresOpens() const { return unloadCounter_ > 0; }
  bool lastNavigationFailed() const { return failed_; }
  const std::string& lastError() const { return lastError_; }
  bool isInitialEmptyDocument() const { return initialEmpty_; }
  // Called once when the active document's load event has been fired (pageshow included).
  void setLoadCallback(std::function<void()> callback) { loadCallback_ = std::move(callback); }

  // Session history. There is one SessionHistory per top-level frame; each frame has its list and current entry.
  SessionHistory& sessionHistory();
  SessionHistoryEntry* currentEntry() const { return currentEntry_.get(); }
  void reload();                    // HTML §7.4.6.1 "reload"
  void traverseByDelta(int delta);  // HTML §7.4.6.2 "traverse the history by a delta", in a later task
  bool canGoBack();
  bool canGoForward();
  // HTML §7.4.4 "URL and history update steps" (pushState and replaceState).
  void updateURLAndHistory(const url::URL&, RefPtr<js::SerializedScriptValue> state, bool replace);
  uint32_t sandboxFlags() const { return sandboxFlags_; }  // html::SandboxFlag bits of the active document

  // loader::ResourceClient
  void responseReceived(loader::Resource&, const loader::ResourceResponse&) override;
  void dataReceived(loader::Resource&, ByteSpan chunk) override;
  void loadFinished(loader::Resource&) override;
  void loadFailed(loader::Resource&, loader::LoadError) override;

 private:
  void beginNavigation(NavigationRequest, uint64_t id);
  void navigateToFragment(const url::URL&, bool replace);
  void navigateToJavascriptURL(NavigationRequest);
  void planFormNavigation(NavigationRequest);
  NavigationRequest requestForEntry(SessionHistoryEntry&, NavigationRequest::Kind);
  // The child frame half of "restore the session history": a frame created while its parent traverses shows its entry.
  bool isRestoringChildren() const;
  void ensureCrossOriginAccess();
  void attachToHistory();  // finds or creates this frame's list when it gets its first document
  std::string keyForChild(const String& name);
  void applyDelta(int delta);
  void applyHistoryStep(int step);  // HTML §7.4.6.2 "apply the history step" for this frame and its descendants
  void activateEntrySameDocument(SessionHistoryEntry&);
  void pushEntry(RefPtr<SessionHistoryEntry>);
  void saveScrollPosition();
  void firePopState();
  void queueHashChange(const String& oldURL, const String& newURL);

  // HTML §7.4.2.4 unloading: beforeunload before the fetch, pagehide/visibilitychange/unload when the new document commits; a
  // document first, then the frames inside it, as Chrome does.
  void promptToUnload();
  void unloadDocument();
  template <typename Fn>
  void forEachFrameInTree(const Fn&);
  template <typename Fn>
  void forEachUnloadingFrame(const Fn&);

  // HTML §7.4.2.3.3 and §7.5.1: unloads the old document, records the history entry, makes the new document active with its parser.
  bool prepareCommit(const url::URL&);
  void commitDocument(const url::URL&, DocumentKind, const std::string& mimeType, const std::string& charset, bool withParser = true);
  void armForDocumentOpen(dom::Document&);
  void commitFromString(const String& html, const url::URL&);
  void updateHistoryForCommit(const url::URL&);
  void appendText(ByteSpan chunk, bool final);
  void applyRefreshHeader(const std::string& value);
  void finishParsing();
  // HTML §13.2.7 "the end" steps 10-15: readyState complete, load at the window, pageshow (as a task).
  void scheduleLoadEventSteps();
  void runLoadEventSteps(dom::Document* document);
  void applyInitialScroll();  // the entry's scroll position, or the URL's fragment

  void cancelProvisionalLoad();
  void cancelDocumentLoad();
  void abortDocument();  // HTML §7.4.2.5 "abort a document": the parser and the load event
  // The navigation ends without a new document: 204, a download, a refused or failed load. Releases a parent waiting for this
  // frame; `fireOwnerLoad` says whether the owner hears `load` (Chrome: on a failure, not on a 204).
  void finishWithoutDocument(bool fireOwnerLoad);
  void fail(const std::string& message);
  void console(int level, const std::string& message);

  Frame& frame_;
  TaskGroup tasks_;  // navigation and load-event tasks; destroyed (cancelled) with the loader
  RefPtr<loader::Resource> provisional_;  // the fetch of a navigation that has not committed yet
  RefPtr<loader::Resource> documentLoad_;  // the active document's body, still arriving
  NavigationRequest pending_;
  std::unique_ptr<html::HTMLDocumentParser> htmlParser_;
  std::unique_ptr<html::XMLDocumentParser> xmlParser_;
  std::unique_ptr<encoding::TextDecoder> textDecoder_;
  std::string textCharset_;
  DocumentKind kind_ = DocumentKind::HTML;
  uint64_t navigationId_ = 0;   // the "ongoing navigation": an older navigation's task or response is ignored
  uint64_t loadEventGeneration_ = 0;  // document.open() counts up: a load-event task from before it is stale
  uint64_t plannedSubmission_ = 0;  // the form navigation waiting in a task; a later navigation takes it away
  uint64_t submissionCounter_ = 0;
  int unloadCounter_ = 0;       // HTML "unload counter": navigation and opening are refused while unload handlers run
  uint32_t sandboxFlags_ = 0;
  bool navigating_ = false, failed_ = false, initialEmpty_ = true, committed_ = false, parserStopped_ = false;
  bool committedRealDocument_ = false;  // anything other than about:blank has committed in this frame
  bool loadEventRunning_ = false;      // inside runLoadEventSteps: from `load` to `pageshow`
  bool restoreScrollPending_ = false;  // the document came from a traversal or reload and has not shown its old position yet
  bool historyLoad_ = false;           // ... from a traversal or reload at all (a manual entry scrolls nowhere)
  NavigationRequest::Kind lastCommitKind_ = NavigationRequest::Kind::Normal;
  std::string lastError_;
  std::function<void()> loadCallback_;
  uint64_t crossOriginAccessRealm_ = 0;  // the serial of the realm whose getters installCrossOriginAccess has wrapped
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::unique_ptr<SessionHistory> history_;  // top-level frames only
  RefPtr<HistoryList> historyList_;
  RefPtr<SessionHistoryEntry> currentEntry_;
  std::map<std::string, unsigned> childKeys_;  // same-named children of the current document seen so far
};

}  // namespace web::browser
