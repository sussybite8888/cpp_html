// FrameLoader and NavigationRequest (docs/design/browser.md §4): HTML §7.4 navigation, response handling by MIME
// type, document creation and streaming into the parser, the document's load-event steps (HTML §13.2.7 "the end").
// Owner after wave 0: browser-navigation.
//
// Wave 0 (w0-webapi-browser, minimal and real): file:, data:, blob: and about:blank/about:srcdoc through the
// ResourceFetcher into html::HTMLDocumentParser (HTML), html::XMLDocumentParser (XML/XHTML/SVG), a synthesized
// <pre> document (text/plain) or a synthesized <img> document (images); fragment navigations update the URL,
// :target and fire hashchange; javascript: URLs run through the ScriptHost. Session history, form submission,
// meta refresh, unload events and cross-origin checks are browser-navigation's.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "base/bytes.h"
#include "base/event_loop.h"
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
  bool replace = false;
  String target;
  enum class Kind : uint8_t { Normal, Reload, BackForward, FormSubmission, Fragment, JavascriptURL, Srcdoc } kind{};
  String srcdoc;  // Kind::Srcdoc: the document source
};

class FrameLoader final : public loader::ResourceClient {
 public:
  explicit FrameLoader(Frame&);
  ~FrameLoader() override;

  // HTML §7.4.2 navigate: fragment navigations run synchronously; other navigations start in a Navigation task.
  void navigate(NavigationRequest);
  void loadInitialEmptyDocument();  // the initial about:blank document, synchronously
  // Commits a document from an in-memory HTML string (Page::loadHTML, srcdoc, javascript: URL results).
  void loadHTMLString(const String& html, const url::URL& url);
  void stopAllLoaders();
  // Drops the parsers of the current document (before the document is replaced or the frame detaches).
  void resetParsers();
  bool isLoading() const;  // a navigation is in flight or the current document has not fired load
  void submitForm(html::FormSubmission);
  bool lastNavigationFailed() const { return failed_; }
  const std::string& lastError() const { return lastError_; }
  bool isInitialEmptyDocument() const { return initialEmpty_; }
  // Called once when the active document's load event has been fired (pageshow included).
  void setLoadCallback(std::function<void()> callback) { loadCallback_ = std::move(callback); }

  // loader::ResourceClient
  void responseReceived(loader::Resource&, const loader::ResourceResponse&) override;
  void dataReceived(loader::Resource&, ByteSpan chunk) override;
  void loadFinished(loader::Resource&) override;
  void loadFailed(loader::Resource&, loader::LoadError) override;

 private:
  enum class DocumentKind : uint8_t { HTML, XML, Text, Image };
  void beginNavigation(NavigationRequest);
  void navigateToFragment(const url::URL&);
  // HTML §7.5.1 "create and initialize a Document object" + the parser for `kind`.
  void commitDocument(const url::URL& url, DocumentKind kind, const std::string& mimeType, const std::string& charset);
  void finishParsing();
  // HTML §13.2.7 "the end" steps 10-15: readyState complete, load at the window, pageshow (as a task).
  void scheduleLoadEventSteps();
  void runLoadEventSteps(dom::Document* document);
  void fail(const std::string& message);

  Frame& frame_;
  TaskGroup tasks_;  // navigation and load-event tasks; destroyed (cancelled) with the loader
  RefPtr<loader::Resource> resource_;
  Bytes textBuffer_;  // DocumentKind::Text bodies
  std::string charset_;
  std::unique_ptr<html::HTMLDocumentParser> htmlParser_;
  std::unique_ptr<html::XMLDocumentParser> xmlParser_;
  DocumentKind kind_ = DocumentKind::HTML;
  url::URL pendingURL_;
  bool navigating_ = false, failed_ = false, initialEmpty_ = true, committed_ = false;
  std::string lastError_;
  std::function<void()> loadCallback_;
};

}  // namespace web::browser
