// HTML §7.4 navigation and §7.5 document loading (wave-0 subset, see frame_loader.h). Owner: browser-navigation.
#include "browser/navigation/frame_loader.h"

#include "browser/frame.h"
#include "browser/page.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "encoding/encoding.h"
#include "html/parser/html_parser.h"
#include "html/xml/xml_parser.h"
#include "js/script/script_host.h"

namespace web::browser {

namespace {

bool isAboutBlankOrSrcdoc(const url::URL& u) {
  return u.scheme() == "about" && (u.pathname() == "blank" || u.pathname() == "srcdoc");
}

// HTML §7.5 "loading a document": which document type a response's MIME type creates (Chrome's set).
bool isXMLMimeType(const std::string& m) {
  return m == "text/xml" || m == "application/xml" || m == "application/xhtml+xml" || m == "image/svg+xml" ||
         (m.size() > 4 && m.compare(m.size() - 4, 4, "+xml") == 0);
}
bool isTextMimeType(const std::string& m) {
  return m == "text/plain" || m == "text/css" || m == "text/javascript" || m == "application/javascript" ||
         m == "application/json" || m == "text/csv" || m == "text/markdown" || m == "text/vtt";
}

String escapeHTML(const String& text) {
  StringBuilder sb;
  for (char16_t c : text.view()) {
    if (c == u'&')
      sb.append(StringView(u"&amp;"));
    else if (c == u'<')
      sb.append(StringView(u"&lt;"));
    else if (c == u'>')
      sb.append(StringView(u"&gt;"));
    else if (c == u'"')
      sb.append(StringView(u"&quot;"));
    else
      sb.append(StringView(&c, 1));
  }
  return sb.releaseString();
}

}  // namespace

FrameLoader::FrameLoader(Frame& frame) : frame_(frame) {}

FrameLoader::~FrameLoader() {
  stopAllLoaders();
  resetParsers();
}

void FrameLoader::loadInitialEmptyDocument() {
  initialEmpty_ = true;
  loadHTMLString(String::emptyString(), url::URL::parse(std::string_view("about:blank")));
  initialEmpty_ = true;
}

void FrameLoader::navigate(NavigationRequest request) {
  dom::Document* doc = frame_.document();
  if (request.kind == NavigationRequest::Kind::Srcdoc) {
    String source = request.srcdoc;
    frame_.page().eventLoop().postTask(
        TaskSource::Navigation,
        [this, source] { loadHTMLString(source, url::URL::parse(std::string_view("about:srcdoc"))); }, &tasks_);
    navigating_ = true;
    return;
  }
  if (!request.url.isValid()) return;
  // HTML §7.4.2 step 15: javascript: URLs evaluate in the current document (as a task).
  if (request.url.scheme() == "javascript") {
    if (!doc || !doc->scriptHost()) return;
    std::string encoded = request.url.serialize().substr(11);
    frame_.page().eventLoop().postTask(
        TaskSource::Navigation,
        [this, encoded] {
          dom::Document* current = frame_.document();
          if (!current || !current->scriptHost()) return;
          String source = url::percentDecodeToString(encoded);
          std::optional<String> result = current->scriptHost()->runJavascriptUrl(*current, source);
          if (result) loadHTMLString(*result, current->url());
        },
        &tasks_);
    return;
  }
  // HTML §7.4.2 step 14: same document except for the fragment -> navigate to a fragment (synchronously).
  if (doc && request.kind != NavigationRequest::Kind::Reload && request.url.fragment() &&
      request.url.serialize(true) == doc->url().serialize(true)) {
    navigateToFragment(request.url);
    return;
  }
  navigating_ = true;
  frame_.page().eventLoop().postTask(TaskSource::Navigation,
                                     [this, request = std::move(request)]() mutable { beginNavigation(std::move(request)); },
                                     &tasks_);
}

// HTML §7.4.2.3.3 "navigate to a fragment": update the URL, :target, then hashchange (queued).
void FrameLoader::navigateToFragment(const url::URL& u) {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc) return;
  String oldURL = doc->url().toString();
  doc->setURL(u);
  std::string fragment = u.fragment().value_or(std::string());
  dom::Element* target = fragment.empty() ? nullptr : doc->getElementById(AtomicString(url::percentDecodeToString(fragment)));
  doc->setCSSTarget(target);
  String newURL = u.toString();
  frame_.page().eventLoop().postTask(
      TaskSource::DOMManipulation,
      [this, doc, oldURL, newURL] {
        if (frame_.document() != doc.get()) return;
        if (dom::EventTarget* w = doc->windowEventTarget())
          w->dispatchEvent(*makeRef<dom::HashChangeEvent>(AtomicString("hashchange"), oldURL, newURL));
      },
      &tasks_);
}

void FrameLoader::beginNavigation(NavigationRequest request) {
  stopAllLoaders();
  navigating_ = true;
  failed_ = false;
  lastError_.clear();
  pendingURL_ = request.url;
  if (isAboutBlankOrSrcdoc(request.url)) {
    loadHTMLString(String::emptyString(), request.url);
    return;
  }
  loader::ResourceRequest r;
  r.url = request.url;
  r.method = request.method;
  r.body = request.body;
  r.bodyContentType = request.contentType;
  r.type = frame_.parent() ? loader::ResourceType::Frame : loader::ResourceType::MainDocument;
  r.mode = loader::RequestMode::Navigate;
  r.credentials = loader::CredentialsMode::Include;
  r.isTopLevelNavigation = frame_.parent() == nullptr;
  r.referrer = request.referrer;
  r.referrerPolicy = request.referrerPolicy;
  if (dom::Document* doc = frame_.document()) r.origin = doc->origin();
  resource_ = frame_.page().fetcher().fetch(r, this);
}

void FrameLoader::loadHTMLString(const String& html, const url::URL& u) {
  stopAllLoaders();
  initialEmpty_ = false;
  failed_ = false;
  commitDocument(u, DocumentKind::HTML, "text/html", "UTF-8");
  if (htmlParser_) {
    htmlParser_->append(html.view());
    finishParsing();
  }
  navigating_ = false;
}

void FrameLoader::stopAllLoaders() {
  if (resource_) {
    resource_->removeClient(this);
    resource_->cancel();
    resource_ = nullptr;
  }
  navigating_ = false;
}

void FrameLoader::resetParsers() {
  htmlParser_.reset();
  xmlParser_.reset();
}

bool FrameLoader::isLoading() const {
  if (navigating_) return true;
  dom::Document* doc = frame_.document();
  return committed_ && doc && !doc->loadEventFinished() && !failed_;
}

// Form submission navigation is browser-navigation's (GET: action URL with the query; POST: the encoded body).
void FrameLoader::submitForm(html::FormSubmission submission) {
  if (submission.method == html::FormSubmission::Method::Dialog) return;
  NavigationRequest request;
  request.url = submission.action;
  request.kind = NavigationRequest::Kind::FormSubmission;
  request.replace = submission.replace;
  request.target = submission.target;
  if (submission.method == html::FormSubmission::Method::Post) {
    request.method = "POST";
    request.body = submission.body;
    request.contentType = submission.contentType;
  }
  navigate(std::move(request));
}

// --- response handling ------------------------------------------------------------------------------------

void FrameLoader::responseReceived(loader::Resource&, const loader::ResourceResponse& response) {
  const std::string& mime = response.mimeType;
  url::URL u = response.url.isValid() ? response.url : pendingURL_;
  DocumentKind kind;
  if (mime.empty() || mime == "text/html")
    kind = DocumentKind::HTML;
  else if (isXMLMimeType(mime))
    kind = DocumentKind::XML;
  else if (isTextMimeType(mime))
    kind = DocumentKind::Text;
  else if (mime.rfind("image/", 0) == 0)
    kind = DocumentKind::Image;
  else {
    fail("unsupported MIME type '" + mime + "' (the navigation is ignored)");
    return;
  }
  charset_ = response.charset;
  commitDocument(u, kind, mime.empty() ? std::string("text/html") : mime, response.charset);
}

void FrameLoader::dataReceived(loader::Resource&, ByteSpan chunk) {
  if (!committed_ || failed_) return;
  switch (kind_) {
    case DocumentKind::HTML:
      if (htmlParser_) htmlParser_->appendBytes(chunk);
      break;
    case DocumentKind::XML:
      if (xmlParser_) xmlParser_->appendBytes(chunk);
      break;
    case DocumentKind::Text:
      textBuffer_.insert(textBuffer_.end(), chunk.begin(), chunk.end());
      break;
    case DocumentKind::Image:
      break;
  }
}

void FrameLoader::loadFinished(loader::Resource&) {
  resource_ = nullptr;
  if (failed_ || !committed_) return;
  if (kind_ == DocumentKind::Text && htmlParser_) {
    // HTML §7.5.4 "page load processing model for text files": a <pre> holding the text (Chrome wraps lines).
    std::optional<encoding::EncodingId> id = encoding::encodingForLabel(std::string_view(charset_));
    String text = encoding::decode(textBuffer_, id ? *id : encoding::EncodingId::Utf8);
    textBuffer_.clear();
    htmlParser_->append(String("<html><head></head><body><pre style=\"word-wrap: break-word; white-space: pre-wrap;\">").view());
    htmlParser_->append(escapeHTML(text).view());
    htmlParser_->append(u"</pre></body></html>");
  }
  finishParsing();
  navigating_ = false;
}

void FrameLoader::loadFailed(loader::Resource& resource, loader::LoadError) {
  resource_ = nullptr;
  fail("cannot load " + resource.request().url.serialize());
}

void FrameLoader::fail(const std::string& message) {
  if (resource_) {
    resource_->removeClient(this);
    resource_ = nullptr;
  }
  navigating_ = false;
  failed_ = true;
  lastError_ = message;
  if (dom::Document* doc = frame_.document(); doc && doc->scriptHost())
    doc->reportException(String::fromUtf8(message), doc->url(), 0, 0);
  // A failed child navigation still fires `load` at its owner (Chrome) and releases the parent's load event.
  if (frame_.parent()) frame_.didFireLoadEvent();
}

// HTML §7.5.1 "create and initialize a Document object", then the parser for the response type.
void FrameLoader::commitDocument(const url::URL& u, DocumentKind kind, const std::string& mimeType,
                                 const std::string& charset) {
  resetParsers();
  dom::Document::Init init;
  init.url = u;
  init.type = kind == DocumentKind::XML ? dom::DocumentType_::XML : dom::DocumentType_::HTML;
  init.contentType = kind == DocumentKind::HTML || kind == DocumentKind::XML ? mimeType : std::string("text/html");
  init.host = &frame_;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  // HTML §7.5.1: about:blank and about:srcdoc documents inherit the creator's (parent's) origin.
  if (isAboutBlankOrSrcdoc(u) && frame_.parent() && frame_.parent()->document())
    doc->setOrigin(frame_.parent()->document()->origin());
  kind_ = kind;
  committed_ = true;
  frame_.installDocument(doc);
  dom::Document* raw = doc.get();
  doc->setDocumentHasLoadEventPending([this, raw] {
    if (frame_.document() == raw) scheduleLoadEventSteps();
  });
  bool scripting = doc->scriptingEnabled();
  if (kind == DocumentKind::XML) {
    html::XMLDocumentParser::Options options;
    options.scriptingEnabled = scripting;
    xmlParser_ = std::make_unique<html::XMLDocumentParser>(*doc, options);
    return;
  }
  html::HTMLDocumentParser::Options options;
  options.scriptingEnabled = scripting;
  if (!charset.empty()) options.transportEncoding = encoding::encodingForLabel(std::string_view(charset));
  htmlParser_ = std::make_unique<html::HTMLDocumentParser>(*doc, options);
  if (kind == DocumentKind::Image) {
    // Chrome's image document: the image centred on a dark background, at its natural size.
    String src = escapeHTML(String::fromUtf8(u.serialize()));
    htmlParser_->append(
        (String("<html><head><meta name=\"viewport\" content=\"width=device-width, minimum-scale=0.1\"></head>"
                "<body style=\"margin: 0px; height: 100%; background-color: rgb(14, 14, 14);\">"
                "<img style=\"display: block; -webkit-user-select: none; margin: auto; background-color: "
                "hsl(0, 0%, 90%); transition: background-color 300ms;\" src=\"") +
         src + "\"></body></html>")
            .view());
  }
}

void FrameLoader::finishParsing() {
  if (htmlParser_ && !htmlParser_->isFinished()) htmlParser_->finish();
  if (xmlParser_ && !xmlParser_->isFinished()) xmlParser_->finish();
}

void FrameLoader::scheduleLoadEventSteps() {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc) return;
  frame_.page().eventLoop().postTask(TaskSource::DOMManipulation, [this, doc] { runLoadEventSteps(doc.get()); }, &tasks_);
}

// HTML §13.2.7 "the end" steps 10-15.
void FrameLoader::runLoadEventSteps(dom::Document* document) {
  if (!document || frame_.document() != document || document->loadEventFinished()) return;
  RefPtr<dom::Document> keep(document);
  document->setReadyState(dom::DocumentReadyState::Complete);
  if (RefPtr<dom::EventTarget> window = document->windowEventTarget()) {
    window->dispatchEvent(*dom::Event::create(AtomicString("load")));
    document->setLoadEventFinished(true);
    window->dispatchEvent(*makeRef<dom::PageTransitionEvent>(AtomicString("pageshow"), false));
  } else {
    document->setLoadEventFinished(true);
  }
  if (frame_.document() != document) return;  // a load handler navigated
  frame_.didFireLoadEvent();
  if (loadCallback_) loadCallback_();
}

}  // namespace web::browser
