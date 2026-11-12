// Document (DOM §4.5, HTML §3.1) and the host interfaces that connect it to
// the browser, scripting and rendering without the dom module depending on
// those layers.
//
// Lifetime: a Document is created by browser::Frame (or standalone in
// tests). It owns its tree and the TreeScope id map; it is kept alive by its
// Frame and by any node/wrapper referencing it. Nodes hold a raw pointer to
// their document (never a counted reference); Document::nodeCount_ counts
// the live ones. When the last reference to the document goes, through any
// release path, while nodes remain, the document tears down (removes its
// children, as WebKit's Document::removedLastRef) and is deleted when its
// last node dies.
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
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/event_loop.h"
#include "base/script_wrappable.h"
#include "dom/element.h"
#include "dom/execution_context.h"
#include "dom/node.h"
#include "dom/tree_scope.h"
#include "gfx/geometry.h"
#include "loader/resource_loader.h"
#include "url/url.h"

namespace web::loader {
class ResourceFetcher;
}

namespace web::dom {

class Attr;
class CDATASection;
class Comment;
class CustomElementDefinition;
class CustomElementRegistry;
class DOMImplementation;
class DocumentFragment;
class DocumentType;
class Event;
class HTMLCollection;
class MutationObserver;
class NodeIterator;
class NodeList;
class ProcessingInstruction;
class Range;
class Selection;
class Text;
class TreeWalker;
class NodeFilter;
class DOMTimerManager;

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
  // Addition (browser-input-focus): HTML §6.6.4 focus() with its FocusOptions. The browser decides focusability itself
  // (a delegatesFocus host focuses its delegate), so callers need not check isFocusable() first.
  virtual void requestFocusWithOptions(Element* newFocus, bool preventScroll, std::optional<bool> focusVisible) {
    requestFocusChange(newFocus);
  }
  // Document is being destroyed (frame navigated away).
  virtual void documentDetached() {}
};

// Module scripts (docs/design/js.md §7). The source is a URL or inline text.
struct ModuleSource {
  std::optional<url::URL> url;
  String inlineText;
  url::URL baseURL;
  int startLine = 1;  // inline modules: the document line of the first character (as classic scripts' startLine)
};
struct ModuleFetchOptions {
  loader::CredentialsMode credentials = loader::CredentialsMode::SameOrigin;
  String integrity;
  String nonce;
  loader::ReferrerPolicy referrerPolicy = loader::ReferrerPolicy::Default;
  bool parserInserted = false;
};
// A fetched module graph, ready to evaluate. js implements it (its subclass
// also exposes the parse error as a js::ScriptValue).
class ModuleScript : public RefCounted<ModuleScript> {
 public:
  ~ModuleScript() override = default;
  virtual bool hasParseError() const = 0;
  // The parse/instantiation error value (empty without one).
  virtual const JSValueSlot& errorValue() const = 0;
};

// Implemented by the js module (js/script/script_host.cpp); no_js.cpp gives
// one whose scriptingEnabled() is false.
class ScriptHost {
 public:
  virtual ~ScriptHost() = default;
  virtual bool scriptingEnabled() const = 0;
  // Runs a classic script; `sourceUrl` and `startLine` (1-based line of the
  // first character, for inline scripts) for stack traces. Reports
  // exceptions to the window's error event. Returns false on parse/throw.
  virtual bool runClassicScript(Document& doc, const String& source, const url::URL& sourceUrl, int startLine,
                                bool mutedErrors) = 0;
  // Fetches the module graph rooted at `source` (async); `ready` runs as a
  // task with the graph, or null on fetch failure.
  virtual void fetchModuleGraph(Document& doc, const ModuleSource& source, const ModuleFetchOptions& options,
                                std::function<void(RefPtr<ModuleScript>)> ready) = 0;
  virtual void evaluateModuleScript(Document& doc, ModuleScript& script) = 0;
  // <script type=importmap>: parses and merges into the document's import map.
  virtual void registerImportMap(Document& doc, const String& json, const url::URL& baseURL) = 0;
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

// One structural change of a parent's child list (ARCHITECTURE.md §8.2),
// with the siblings at the time of the change.
struct ChildChange {
  enum class Type : uint8_t { Inserted, Removed, TextChanged } type;
  Node* previousSibling = nullptr;
  Node* nextSibling = nullptr;
  Node* changed = nullptr;  // the inserted/removed child, or the Text whose data changed
};

// Implemented by the style/layout glue (style::StyleEngine). Called from the
// node.cpp/element.cpp mutation paths in spec order.
class RenderingHost {
 public:
  virtual ~RenderingHost() = default;
  // A node with a layout object is being destroyed.
  virtual void nodeWillBeDestroyed(Node& node) = 0;
  // `child` is about to be removed; its parent is still set (DOM "remove",
  // before the node is detached).
  virtual void nodeWillBeRemoved(Node& child) = 0;
  // `root` (now detached) was removed from the tree.
  virtual void subtreeRemoved(Node& root) = 0;
  // After a child was inserted or removed, or a child Text node's data
  // changed ("children changed steps").
  virtual void childrenChanged(ContainerNode& parent, const ChildChange& change) = 0;
  // Style dirtiness changed on `node` (already recorded via Node flags).
  virtual void styleInvalidated(Node& node, StyleChangeType type) = 0;
  // Attribute/class/id/pseudo-class state changes for selector invalidation.
  virtual void attributeChanged(Element& element, const QualifiedName& name) = 0;
  virtual void classAttributeChanged(Element& element, const std::vector<AtomicString>& oldClasses,
                                     const std::vector<AtomicString>& newClasses) = 0;
  virtual void idChanged(Element& element, const AtomicString& oldId, const AtomicString& newId) = 0;
  virtual void pseudoStateChanged(Element& element, PseudoState state) = 0;
  // Text content changed (layout text relayout).
  virtual void textChanged(CharacterData& node) = 0;
  // A style sheet was added/removed/changed in the document.
  virtual void styleSheetsChanged(Document& document) = 0;
};

using ElementFactoryFn = std::function<RefPtr<Element>(Document&, const QualifiedName&, bool createdByParser)>;
// Registers a factory for a namespace (html/svg/mathml modules call this at
// startup from their own registration file; see WORKPLAN ownership rules).
void registerElementFactory(const AtomicString& namespaceURI, ElementFactoryFn factory);
// The HTMLUnknownElement factory used for a failed synchronous custom element
// construction (DOM "create an element" step 6.1.3); html registers it. Without
// one the HTML namespace factory is used.
void registerUnknownElementFactory(ElementFactoryFn factory);

// --- Document ------------------------------------------------------------------------

// Document implements ExecutionContext for Window realms
// (ARCHITECTURE.md §6.10).
class Document : public ContainerNode, public TreeScope, public ExecutionContext {
  DEFINE_WRAPPERTYPEINFO();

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
  const url::URL& url() const override { return url_; }
  void setURL(const url::URL& url);
  const url::URL& baseURL() const override;  // document base URL (fallback base + <base>)
  void setBaseElementURL(const url::URL& url);  // from <base href>
  String documentURI() const { return url_.toString(); }
  String URL() const { return url_.toString(); }
  // Serialized origin ("null" for opaque). Defaults to the URL's origin;
  // browser overrides it (about:blank inheritance, sandboxing).
  const std::string& origin() const override { return origin_; }
  void setOrigin(std::string origin);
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
  // The hover and active chains (CSS Selectors 4 §9.1-9.2 :hover/:active): the element and its flat-tree ancestors, as
  // they were when it was set. The bits are cleared on that recorded chain, so an ancestor a DOM move left behind loses
  // :hover too. A hovered or active element that leaves the document hands its state to its nearest ancestor of the
  // recorded chain that is still connected (Blink's HoveredElementDetached).
  Element* hoverElement() const { return hoverElement_.get(); }
  void setHoverElement(RefPtr<Element> element);
  Element* activeHoverElement() const { return activeElement_.get(); }
  void setActiveHoverElement(RefPtr<Element> element);
  // Called when a tree mutation disconnected the focused, hovered or active element (checked on every tree change).
  // The focused element is dropped at once (HTML §6.6.4 focus fixup: activeElement falls back to the body), and the
  // FocusedElementRemovedHook runs from a microtask, where the browser fires blur/focusout at the removed element as
  // Chrome does; the hover and active chains are repaired from the same microtask.
  using FocusedElementRemovedHook = void (*)(Document&, Element& removed);
  static void setFocusedElementRemovedHook(FocusedElementRemovedHook hook);
  // The browsing context goes away: removed-focus notifications still waiting for their microtask are dropped (they hold
  // wrappers, which must be released before the realm shuts down).
  void dropPendingFocusRemovals() { pendingRemovedFocus_.clear(); }
  // HTML §7.4.6.3 "scroll to the fragment": setCSSTarget with a new element is the moment the fragment indicates it; the
  // browser runs the focusing steps for it from this hook (navigation sets :target there).
  using IndicatedElementHook = void (*)(Document&, Element& target);
  static void setIndicatedElementHook(IndicatedElementHook hook);
  // DOM §2.10 "inner invoke" steps 8-10 and 13: the Window's current event (window.event) around each listener call. The
  // browser installs the hook, which maps a listener to its realm's global Window; dom only calls it.
  class CurrentEventHooks {
   public:
    virtual ~CurrentEventHooks() = default;
    // The global of the listener's callback realm when it is a Window (as an EventTarget), else null.
    virtual EventTarget* windowForListener(EventListener& listener) = 0;
    virtual Event* currentEvent(EventTarget& window) = 0;
    virtual void setCurrentEvent(EventTarget& window, Event* event) = 0;
  };
  static void setCurrentEventHooks(CurrentEventHooks* hooks);
  static CurrentEventHooks* currentEventHooks();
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
  // HTML §3.2.3 [HTMLConstructor] step 10 (empty construction stack): a new
  // element for `definition` with state "custom" (no upgrade is queued).
  RefPtr<Element> createElementForHTMLConstructor(CustomElementDefinition& definition);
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
  // DOM §4.5 "adopt": removes node from its parent, then moves its
  // shadow-including subtree to this document (adoptedCallback reactions,
  // adopting steps).
  void adoptNodeInternal(Node& node);
  // NodeIterators created by this document, for the "NodeIterator
  // pre-removing steps" (pruned once nothing else references them).
  void forEachNodeIterator(const std::function<void(NodeIterator&)>& fn);
  // HTML "allow declarative shadow roots" (false for DOMParser documents and
  // createHTMLDocument; copied by clone).
  bool allowDeclarativeShadowRoots() const { return allowDeclarativeShadowRoots_; }
  void setAllowDeclarativeShadowRoots(bool v) { allowDeclarativeShadowRoots_ = v; }

  // --- collections (live) --------------------------------------------------------
  RefPtr<NodeList> getElementsByName(const AtomicString& name);  // live NodeList (HTML §3.1.5)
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
  // Clearing the host (Frame::detach) runs the context destroyed steps.
  void setHost(DocumentHost* host);
  ScriptHost* scriptHost() const { return scriptHost_; }
  void setScriptHost(ScriptHost* s) { scriptHost_ = s; }
  bool scriptingEnabled() const { return !inertScripting_ && scriptHost_ && scriptHost_->scriptingEnabled() && host_; }
  // The document's own engine (its StyleEngine), else the process-wide default that documents without a rendering
  // host share (DOMParser results, createHTMLDocument(), template contents): selector queries only read the DOM.
  SelectorEngine* selectorEngine() const { return selectorEngine_ ? selectorEngine_ : defaultSelectorEngine(); }
  void setSelectorEngine(SelectorEngine* e) { selectorEngine_ = e; }
  static SelectorEngine*& defaultSelectorEngine() {
    static SelectorEngine* engine = nullptr;
    return engine;
  }
  static void setDefaultSelectorEngine(SelectorEngine* e) { defaultSelectorEngine() = e; }
  RenderingHost* renderingHost() const { return renderingHost_; }
  void setRenderingHost(RenderingHost* r) { renderingHost_ = r; }
  bool hasHost() const { return host_ != nullptr; }
  EventTarget* windowEventTarget() const { return host_ ? host_->windowEventTarget() : nullptr; }
  CustomElementRegistry* customElementRegistry() const { return customElements_.get(); }
  void setCustomElementRegistry(RefPtr<CustomElementRegistry> r);

  // --- tree version & observers ----------------------------------------------------
  uint64_t domTreeVersion() const { return treeVersion_; }
  void incrementTreeVersion() {
    ++treeVersion_;
    if (focusedElement_ || hoverElement_ || activeElement_) checkInteractionTargetsConnected();
  }
  uint64_t styleVersion() const { return styleVersion_; }
  void incrementStyleVersion() { ++styleVersion_; }
  // Live Range registry for boundary-point updates (DOM §5.2 "live range").
  void attachRange(Range& range);
  void detachRange(Range& range);
  const std::set<Range*>& liveRanges() const { return ranges_; }
  // The document's Selection (Selection API document.getSelection()), created on first use; null when the document
  // has no browsing context (no host) or is torn down. Window::getSelection forwards here.
  RefPtr<Selection> getSelection();
  // The Selection when one exists, without creating it.
  Selection* selectionIfCreated() const { return selection_.get(); }
  // Node accounting (see header comment): the live nodes other than the document.
  void nodeCreated() { ++nodeCount_; }
  void nodeDestroyed() {
    if (--nodeCount_ == 0) deleteIfUnreferenced();  // may delete this
  }
  size_t nodeCount() const { return nodeCount_; }
  // Documents alive in the process (tests check that none leaks).
  static size_t liveDocumentCount();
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
  // HTML §4.2.7 "has a style sheet that is blocking scripts": parser-inserted
  // style sheets still loading. The parser waits for zero before running a
  // parsing-blocking script.
  int scriptBlockingStyleSheetCount() const { return scriptBlockingStyleSheets_; }
  void addScriptBlockingStyleSheet() { ++scriptBlockingStyleSheets_; }
  void removeScriptBlockingStyleSheet();
  // Runs `callback` (once) when scriptBlockingStyleSheetCount() next drops to
  // zero, or immediately if it is zero.
  void whenScriptBlockingStyleSheetsLoaded(std::function<void()> callback);
  // HTML §4.2.7 render-blocking resources (blocking=render, stylesheets in
  // head, preloaded fonts): rendering is suppressed while non-zero.
  int renderBlockingResourceCount() const { return renderBlockingResources_; }
  void addRenderBlockingResource() { ++renderBlockingResources_; }
  void removeRenderBlockingResource();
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
  // HTML §4.12.1.1: document.currentScript (an HTML or SVG script element).
  Element* currentScript() const { return currentScript_.get(); }
  void setCurrentScript(Element* script) { currentScript_ = script; }
  // HTML §8.4 dynamic markup insertion counters.
  unsigned ignoreDestructiveWritesCounter() const { return ignoreDestructiveWritesCounter_; }
  void incrementIgnoreDestructiveWritesCounter() { ++ignoreDestructiveWritesCounter_; }
  void decrementIgnoreDestructiveWritesCounter() {
    if (ignoreDestructiveWritesCounter_) --ignoreDestructiveWritesCounter_;
  }
  unsigned throwOnDynamicMarkupInsertionCounter() const { return throwOnDynamicMarkupInsertionCounter_; }
  void incrementThrowOnDynamicMarkupInsertionCounter() { ++throwOnDynamicMarkupInsertionCounter_; }
  void decrementThrowOnDynamicMarkupInsertionCounter() {
    if (throwOnDynamicMarkupInsertionCounter_) --throwOnDynamicMarkupInsertionCounter_;
  }
  // Per-document state owned by higher modules (html::ScriptRunner, ...),
  // keyed by the address of a static object of the owning module.
  RefCountedBase* supplement(const void* key) const;
  void setSupplement(const void* key, RefPtr<RefCountedBase> data);
  // Form submission / navigation helpers are on the host.

  // --- events --------------------------------------------------------------------
  EventTarget* eventParent(Event& event) override;
  void dispatchWindowEvent(const AtomicString& type);
  // Fires DOMContentLoaded + readystatechange; called by the parser when done.
  void finishedParsing();
  const ScriptWrappable* wrapperOwner() const override { return nullptr; }
  void traceJS(JSTracer& tracer) const override;

  // --- ExecutionContext (ARCHITECTURE.md §6.10) -----------------------------
  // The host's loop, or a document-owned fallback loop for inert documents.
  EventLoop& eventLoop() override;
  TaskGroup& taskGroup() override { return taskGroup_; }
  // The host's fetcher, or a document-owned fallback for inert documents.
  loader::ResourceFetcher& fetcher() override;
  const std::string& storageKey() const override { return storageKey_; }
  bool isSecureContext() const override;
  bool isWindowContext() const override { return true; }
  DOMTimerManager& timers() override;
  void reportException(const String& message, const url::URL& url, int line, int column) override;
  Document* responsibleDocument() override { return this; }

 private:
  explicit Document(const Init& init);
  friend class Node;
  friend class Element;
  void updateOriginAndStorageKey();
  // RefCountedBase: the last reference went; deletes, or tears the tree down
  // and defers deletion to the last node's death.
  void removedLastRef() override;
  void deleteIfUnreferenced();
  // The destructor's teardown; also run when the last reference goes while
  // nodes remain. Repeatable: it drops whatever the document holds again.
  void tearDown();
  bool tearingDown_ = false, tornDown_ = false, deleting_ = false;
  url::URL url_, baseElementURL_;
  std::string origin_, storageKey_;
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
  std::unique_ptr<loader::ResourceFetcher> fallbackFetcher_;
  TaskGroup taskGroup_;
  std::unique_ptr<DOMTimerManager> timers_;
  RefPtr<Element> currentScript_;
  std::vector<std::pair<const void*, RefPtr<RefCountedBase>>> supplements_;
  std::vector<std::function<void()>> scriptBlockingSheetCallbacks_;
  RefPtr<CustomElementRegistry> customElements_;
  std::unique_ptr<DOMImplementation> implementation_;
  RefPtr<Document> templateDocument_;
  void checkInteractionTargetsConnected();
  void repairInteractionChains(RefPtr<Element> removedFocus);
  RefPtr<Element> focusedElement_, hoverElement_, activeElement_, cssTarget_, fullscreenElement_;
  std::vector<RefPtr<Element>> hoverChain_, activeChain_;  // the chains as recorded by setHover/ActiveHoverElement
  // Removed while focused, waiting for the microtask. A WrapperRef held here (untraced) keeps the element's wrapper, and
  // with it the element's JS listeners, alive until blur has fired, however unreachable the element is.
  std::vector<WrapperRef<Element>> pendingRemovedFocus_;
  bool interactionRepairQueued_ = false;
  std::vector<RefPtr<Element>> topLayer_;
  std::set<Range*> ranges_;
  std::vector<RefPtr<NodeIterator>> nodeIterators_;
  RefPtr<Selection> selection_;
  RefPtr<RefCountedBase> styleSheetList_;
  std::function<void()> fireLoad_;
  void* parser_ = nullptr;
  uint64_t treeVersion_ = 0, styleVersion_ = 0;
  size_t nodeCount_ = 0;
  int scriptBlockingStyleSheets_ = 0, renderBlockingResources_ = 0, loadEventDelayCount_ = 0;
  unsigned ignoreDestructiveWritesCounter_ = 0, throwOnDynamicMarkupInsertionCounter_ = 0;
  bool inertScripting_ = false, parsing_ = false, loadEventFinished_ = false, needsLayout_ = true, styleSheetsDirty_ = true;
  bool visible_ = true, designMode_ = false, isTemplateDocument_ = false, allowDeclarativeShadowRoots_ = false;
};

}  // namespace web::dom
