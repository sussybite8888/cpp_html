// Document (DOM §4.5, HTML §3.1) and the host interfaces that connect it to
// the browser, scripting and rendering without the dom module depending on
// those layers.
//
// Lifetime: a Document is created by browser::Frame (or standalone in
// tests). It owns its tree and the TreeScope id map; it is kept alive by its
// Frame and by any node/wrapper referencing it (nodes hold a raw pointer to
// their document, but the Frame guarantees the document outlives detached
// nodes by keeping it in a "detached documents" list until no nodes remain:
// Document::nodeCount_ tracks live nodes).
//
// The Document is also the hub for cross-module services:
//   * DocumentHost: frame services (event loop, fetcher, window target,
//     viewport, navigation, rendering scheduling), null for inert documents
//     (DOMParser, createHTMLDocument, templates' documents).
//   * ScriptHost: compiling/running scripts and creating JS callbacks.
//   * SelectorEngine: selector parsing/matching for querySelector/matches.
//   * RenderingHost: style/layout invalidation sink.
//   * ElementFactory registry: tag name -> element class (html/svg/mathml).
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/event_loop.h"
#include "dom/element.h"
#include "dom/node.h"
#include "dom/tree_scope.h"
#include "gfx/geometry.h"
#include "url/url.h"

namespace web::loader {
class ResourceFetcher;
}

namespace web::dom {

class Attr;
class CDATASection;
class Comment;
class CustomElementRegistry;
class DOMImplementation;
class DocumentFragment;
class DocumentType;
class Event;
class HTMLCollection;
class MutationObserver;
class NodeIterator;
class ProcessingInstruction;
class Range;
class Selection;
class Text;
class TreeWalker;
class NodeFilter;

enum class DocumentMode : uint8_t { NoQuirks, LimitedQuirks, Quirks };
enum class DocumentReadyState : uint8_t { Loading, Interactive, Complete };
enum class DocumentType_ : uint8_t { HTML, XML };

// --- Host interfaces ---------------------------------------------------------------

// Implemented by browser::Frame. All methods main-thread.
class DocumentHost {
 public:
  virtual ~DocumentHost() = default;
  virtual EventLoop& eventLoop() = 0;
  virtual loader::ResourceFetcher& fetcher() = 0;
  // The Window object (an EventTarget) for event path and window events.
  virtual EventTarget* windowEventTarget() = 0;
  virtual gfx::IntSize viewportSize() const = 0;
  virtual float deviceScaleFactor() const = 0;
  virtual bool isTopLevel() const = 0;
  virtual bool hasFocus() const = 0;
  // Schedules "update the rendering" for the next rendering opportunity.
  virtual void scheduleRenderingUpdate() = 0;
  // Forces style + layout now (for getComputedStyle/getBoundingClientRect).
  virtual void updateStyleAndLayout() = 0;
  virtual void navigate(const url::URL& url, const String& target, bool replace) = 0;
  virtual String userAgent() const = 0;
  virtual void didChangeTitle(const String& title) {}
  virtual void didFinishParsing() {}
  virtual void didFireLoadEvent() {}
  virtual void setCursor(const String& cssCursor) {}
  virtual void requestFocusChange(Element* newFocus) {}
  // Document is being destroyed (frame navigated away).
  virtual void documentDetached() {}
};

// Implemented by the js module (js/script_host.cpp).
class ScriptHost {
 public:
  virtual ~ScriptHost() = default;
  virtual bool scriptingEnabled() const = 0;
  // Runs a classic script; `sourceUrl` for stack traces. Reports exceptions
  // to the window's error event. Returns false on parse/throw.
  virtual bool runClassicScript(Document& doc, const String& source, const url::URL& sourceUrl, bool mutedErrors) = 0;
  // Module graph: fetch dependencies via the fetcher, evaluate, invoke done.
  virtual void runModuleScript(Document& doc, const String& source, const url::URL& baseUrl,
                               std::function<void(bool ok)> done) = 0;
  virtual void runInlineModuleScript(Document& doc, const String& source, const url::URL& baseUrl, std::function<void(bool ok)> done) = 0;
  // Creates a listener from an event handler content attribute body.
  virtual RefPtr<EventListener> createAttributeEventHandler(Element& element, const AtomicString& eventType,
                                                            const String& body, const url::URL& sourceUrl, int line) = 0;
  // Runs javascript: URLs; returns the result string if any.
  virtual std::optional<String> runJavascriptUrl(Document& doc, const String& source) = 0;
  // Called when the document's realm should be torn down.
  virtual void documentDetached(Document& doc) = 0;
  // Pending microtasks / JS jobs for the document's realm.
  virtual void performMicrotaskCheckpoint() = 0;
  // Dispatches an error event for an uncaught exception-like situation
  // originating in C++ (e.g. event handler compile errors).
  virtual void reportException(Document& doc, const String& message, const url::URL& url, int line, int column) = 0;
};

// Implemented by the style module.
class SelectorEngine {
 public:
  virtual ~SelectorEngine() = default;
  class Compiled : public RefCounted<Compiled> {
   public:
    ~Compiled() override = default;
  };
  // Parses a selector list; returns null and throws SyntaxError on failure.
  virtual RefPtr<Compiled> compile(const String& selectors, Document& document, ExceptionState& es) = 0;
  // Does `element` match? `scope` is the :scope element (null = document).
  virtual bool matches(const Compiled& selectors, Element& element, const Node* scope) = 0;
  // All matching elements in tree order within root's descendants.
  virtual void queryAll(const Compiled& selectors, ContainerNode& root, std::vector<Element*>& out, bool firstOnly) = 0;
};

// Implemented by the style/layout glue (style::StyleEngine).
class RenderingHost {
 public:
  virtual ~RenderingHost() = default;
  // A node with a layout object is being destroyed or removed.
  virtual void nodeWillBeDestroyed(Node& node) = 0;
  virtual void subtreeRemoved(Node& root) = 0;
  // Style dirtiness changed on `node` (already recorded via Node flags).
  virtual void styleInvalidated(Node& node, StyleChangeType type) = 0;
  // Attribute/class/id/pseudo-class state changes for selector invalidation.
  virtual void attributeChanged(Element& element, const QualifiedName& name) = 0;
  virtual void classAttributeChanged(Element& element, const std::vector<AtomicString>& oldClasses,
                                     const std::vector<AtomicString>& newClasses) = 0;
  virtual void pseudoStateChanged(Element& element, const char* pseudoClass) = 0;
  // Text content changed (layout text relayout).
  virtual void textChanged(CharacterData& node) = 0;
  // A style sheet was added/removed/changed in the document.
  virtual void styleSheetsChanged(Document& document) = 0;
};

using ElementFactoryFn = std::function<RefPtr<Element>(Document&, const QualifiedName&, bool createdByParser)>;
// Registers a factory for a namespace (html/svg/mathml modules call this at
// startup from their own registration file; see WORKPLAN ownership rules).
void registerElementFactory(const AtomicString& namespaceURI, ElementFactoryFn factory);

// --- Document ------------------------------------------------------------------------

class Document : public ContainerNode, public TreeScope {
 public:
  struct Init {
    url::URL url;
    DocumentType_ type = DocumentType_::HTML;
    std::string contentType = "text/html";
    DocumentHost* host = nullptr;
    bool inertScripting = false;  // DOMParser/XHR documents never run scripts
  };
  static RefPtr<Document> create(const Init& init);
  // Convenience for tests: an HTML document with no host.
  static RefPtr<Document> createHTML(const url::URL& url = url::URL::parse(std::string_view("about:blank")));
  ~Document() override;

  // --- node -------------------------------------------------------------------------
  String nodeName() const override { return "#document"; }
  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  Document& document() const = delete;  // use *this

  // --- identity -------------------------------------------------------------------
  const url::URL& url() const { return url_; }
  void setURL(const url::URL& url);
  const url::URL& baseURL() const;  // document base URL (fallback base + <base>)
  void setBaseElementURL(const url::URL& url);  // from <base href>
  String documentURI() const { return url_.toString(); }
  String URL() const { return url_.toString(); }
  String origin() const { return String::fromLatin1(url_.origin()); }
  const std::string& contentType() const { return contentType_; }
  bool isHTMLDocument() const { return type_ == DocumentType_::HTML; }
  bool isXMLDocument() const { return type_ == DocumentType_::XML; }
  bool isSVGDocument() const;
  DocumentMode mode() const { return mode_; }
  bool inQuirksMode() const { return mode_ == DocumentMode::Quirks; }
  bool inLimitedQuirksMode() const { return mode_ == DocumentMode::LimitedQuirks; }
  void setMode(DocumentMode m) { mode_ = m; }
  String compatMode() const { return inQuirksMode() ? "BackCompat" : "CSS1Compat"; }
  const String& characterSet() const { return encoding_; }
  void setCharacterSet(const String& label) { encoding_ = label; }
  DocumentReadyState readyState() const { return readyState_; }
  void setReadyState(DocumentReadyState s);
  String referrer() const { return referrer_; }
  void setReferrer(const String& r) { referrer_ = r; }
  String cookie(ExceptionState& es) const;
  void setCookie(const String& value, ExceptionState& es);
  String lastModified() const;
  String title() const;
  void setTitle(const String& title);
  String dir() const;
  void setDir(const String& dir);
  String designMode() const { return designMode_ ? "on" : "off"; }
  void setDesignMode(const String& v);
  bool hidden() const { return !visible_; }
  String visibilityState() const { return visible_ ? "visible" : "hidden"; }
  void setVisible(bool v);
  bool hasFocus() const;

  // --- tree accessors ----------------------------------------------------------
  DocumentType* doctype() const;
  Element* documentElement() const;
  Element* body() const;          // first <body> or <frameset> child of html
  void setBody(RefPtr<Element> body, ExceptionState& es);
  Element* head() const;
  Element* titleElement() const;
  DOMImplementation& implementation();
  Element* scrollingElement();     // CSSOM View: body in quirks mode, html otherwise
  Element* activeElement() const;  // focused element retargeted, body fallback
  Element* focusedElement() const { return focusedElement_.get(); }
  void setFocusedElement(RefPtr<Element> element);  // browser focus controller
  Element* hoverElement() const { return hoverElement_.get(); }
  void setHoverElement(RefPtr<Element> element);
  Element* activeHoverElement() const { return activeElement_.get(); }
  void setActiveHoverElement(RefPtr<Element> element);
  Element* pointerLockElement() const { return nullptr; }
  Element* fullscreenElement() const { return fullscreenElement_.get(); }
  void setFullscreenElement(RefPtr<Element> element) { fullscreenElement_ = std::move(element); }
  Element* cssTarget() const { return cssTarget_.get(); }  // :target
  void setCSSTarget(RefPtr<Element> element);
  // Top layer (dialog/popover/fullscreen) in order.
  const std::vector<RefPtr<Element>>& topLayerElements() const { return topLayer_; }
  void addToTopLayer(Element& element);
  void removeFromTopLayer(Element& element);

  // --- creation -----------------------------------------------------------------
  RefPtr<Element> createElement(const AtomicString& localName, ExceptionState& es);
  RefPtr<Element> createElement(const AtomicString& localName, const AtomicString& isValue, ExceptionState& es);
  RefPtr<Element> createElementNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, ExceptionState& es);
  RefPtr<Element> createElementNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, const AtomicString& isValue,
                                  ExceptionState& es);
  // DOM "create an element" (used by the parser; no name validation).
  RefPtr<Element> createElement(const QualifiedName& name, bool createdByParser, const AtomicString& isValue = AtomicString::null(),
                                bool synchronousCustomElements = false);
  RefPtr<DocumentFragment> createDocumentFragment();
  RefPtr<Text> createTextNode(const String& data);
  RefPtr<CDATASection> createCDATASection(const String& data, ExceptionState& es);
  RefPtr<Comment> createComment(const String& data);
  RefPtr<ProcessingInstruction> createProcessingInstruction(const String& target, const String& data, ExceptionState& es);
  RefPtr<Attr> createAttribute(const AtomicString& localName, ExceptionState& es);
  RefPtr<Attr> createAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, ExceptionState& es);
  RefPtr<Node> importNode(Node& node, bool deep, ExceptionState& es);
  RefPtr<Node> adoptNode(Node& node, ExceptionState& es);
  RefPtr<Event> createEvent(const String& interfaceName, ExceptionState& es);
  RefPtr<Range> createRange();
  RefPtr<NodeIterator> createNodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
  RefPtr<TreeWalker> createTreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
  // DOM "adopt" (used by insert when documents differ).
  void adoptNodeInternal(Node& node);

  // --- collections (live) --------------------------------------------------------
  RefPtr<HTMLCollection> getElementsByName(const AtomicString& name);
  RefPtr<HTMLCollection> images();
  RefPtr<HTMLCollection> embeds();
  RefPtr<HTMLCollection> plugins();
  RefPtr<HTMLCollection> links();
  RefPtr<HTMLCollection> forms();
  RefPtr<HTMLCollection> scripts();
  RefPtr<HTMLCollection> anchors();
  RefPtr<HTMLCollection> applets();
  RefPtr<HTMLCollection> all();  // HTMLAllCollection semantics via bindings

  // --- hosts -------------------------------------------------------------------------
  DocumentHost* host() const { return host_; }
  void setHost(DocumentHost* host) { host_ = host; }
  ScriptHost* scriptHost() const { return scriptHost_; }
  void setScriptHost(ScriptHost* s) { scriptHost_ = s; }
  bool scriptingEnabled() const { return !inertScripting_ && scriptHost_ && scriptHost_->scriptingEnabled() && host_; }
  SelectorEngine* selectorEngine() const { return selectorEngine_; }
  void setSelectorEngine(SelectorEngine* e) { selectorEngine_ = e; }
  RenderingHost* renderingHost() const { return renderingHost_; }
  void setRenderingHost(RenderingHost* r) { renderingHost_ = r; }
  EventLoop* eventLoop() const;  // host's loop, or a document-owned fallback loop for inert docs
  loader::ResourceFetcher* fetcher() const;
  EventTarget* windowEventTarget() const { return host_ ? host_->windowEventTarget() : nullptr; }
  CustomElementRegistry* customElementRegistry() const { return customElements_.get(); }
  void setCustomElementRegistry(RefPtr<CustomElementRegistry> r);

  // --- tree version & observers ----------------------------------------------------
  uint64_t domTreeVersion() const { return treeVersion_; }
  void incrementTreeVersion() { ++treeVersion_; }
  uint64_t styleVersion() const { return styleVersion_; }
  void incrementStyleVersion() { ++styleVersion_; }
  // Live Range registry for boundary-point updates (DOM §5.2 "live range").
  void attachRange(Range& range);
  void detachRange(Range& range);
  const std::set<Range*>& liveRanges() const { return ranges_; }
  // Node accounting (see header comment).
  void nodeCreated() { ++nodeCount_; }
  void nodeDestroyed() { --nodeCount_; }
  size_t nodeCount() const { return nodeCount_; }
  // Throw-away documents (createHTMLDocument, template contents owner).
  Document& ensureTemplateDocument();
  bool isTemplateDocument() const { return isTemplateDocument_; }

  // --- rendering flags ----------------------------------------------------------------
  // The document-level "needs style recalc / layout" summary bits.
  bool needsStyleRecalc() const { return childNeedsStyleRecalc() || Node::needsStyleRecalc() || styleSheetsDirty_; }
  bool needsLayoutTreeUpdate() const { return needsLayout_; }
  void setNeedsLayout(bool v = true) { needsLayout_ = v; }
  bool styleSheetsDirty() const { return styleSheetsDirty_; }
  void setStyleSheetsDirty(bool v);
  // Called by the browser at a rendering opportunity; runs style, layout
  // (via RenderingHost) and the resize/scroll/animation steps hosts hook in.
  void updateStyleAndLayoutIfNeeded();
  // Pending stylesheet loads block rendering and script execution (HTML §4.2.7).
  int pendingStylesheetCount() const { return pendingStylesheets_; }
  void addPendingStylesheet() { ++pendingStylesheets_; }
  void removePendingStylesheet();
  bool haveRenderBlockingResourcesLoaded() const { return pendingStylesheets_ == 0; }
  // Document-level style sheets list is owned by style:: and stored opaquely.
  RefCountedBase* styleSheetListData() const { return styleSheetList_.get(); }
  void setStyleSheetListData(RefPtr<RefCountedBase> d) { styleSheetList_ = std::move(d); }
  // Element with id "x" for :target and fragment navigation; TreeScope has getElementById.

  // --- parsing / loading state (driven by html parser and browser) --------------
  bool parsing() const { return parsing_; }
  void setParsing(bool p) { parsing_ = p; }
  // "the document is fully active / load complete" bookkeeping.
  bool loadEventFinished() const { return loadEventFinished_; }
  void setLoadEventFinished(bool v) { loadEventFinished_ = v; }
  // Delayed load events (images, iframes) counter; load fires at zero.
  void incrementLoadEventDelayCount() { ++loadEventDelayCount_; }
  void decrementLoadEventDelayCount();
  int loadEventDelayCount() const { return loadEventDelayCount_; }
  void setDocumentHasLoadEventPending(std::function<void()> fire) { fireLoad_ = std::move(fire); }
  // open()/close()/write() are implemented by the html parser module (hooks).
  void* parserPointer() const { return parser_; }
  void setParserPointer(void* p) { parser_ = p; }
  // Form submission / navigation helpers are on the host.

  // --- events --------------------------------------------------------------------
  EventTarget* eventParent(Event& event) override;
  void dispatchWindowEvent(const AtomicString& type);
  // Fires DOMContentLoaded + readystatechange; called by the parser when done.
  void finishedParsing();
  const ScriptWrappable* wrapperOwner() const override { return nullptr; }
  void traceJS(JSTracer& tracer) const override;

 private:
  explicit Document(const Init& init);
  friend class Node;
  friend class Element;
  url::URL url_, baseElementURL_;
  mutable url::URL cachedBaseURL_;
  DocumentType_ type_;
  std::string contentType_;
  DocumentMode mode_ = DocumentMode::NoQuirks;
  String encoding_ = "UTF-8";
  String referrer_;
  DocumentReadyState readyState_ = DocumentReadyState::Loading;
  DocumentHost* host_ = nullptr;
  ScriptHost* scriptHost_ = nullptr;
  SelectorEngine* selectorEngine_ = nullptr;
  RenderingHost* renderingHost_ = nullptr;
  std::unique_ptr<EventLoop> fallbackLoop_;
  RefPtr<CustomElementRegistry> customElements_;
  std::unique_ptr<DOMImplementation> implementation_;
  RefPtr<Document> templateDocument_;
  RefPtr<Element> focusedElement_, hoverElement_, activeElement_, cssTarget_, fullscreenElement_;
  std::vector<RefPtr<Element>> topLayer_;
  std::set<Range*> ranges_;
  RefPtr<RefCountedBase> styleSheetList_;
  std::function<void()> fireLoad_;
  void* parser_ = nullptr;
  uint64_t treeVersion_ = 0, styleVersion_ = 0;
  size_t nodeCount_ = 0;
  int pendingStylesheets_ = 0, loadEventDelayCount_ = 0;
  bool inertScripting_ = false, parsing_ = false, loadEventFinished_ = false, needsLayout_ = true, styleSheetsDirty_ = true;
  bool visible_ = true, designMode_ = false, isTemplateDocument_ = false;
};

}  // namespace web::dom
