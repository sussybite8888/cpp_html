#include "dom/document.h"

#include <algorithm>
#include <unordered_map>

#include "base/log.h"
#include "base/string_utils.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/custom_elements.h"
#include "dom/document_type.h"
#include "dom/event.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/timers.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"
#include "loader/cookie_jar.h"
#include "loader/resource_loader.h"

namespace web::dom {

namespace {
std::unordered_map<AtomicString, ElementFactoryFn>& factories() {
  static auto* f = new std::unordered_map<AtomicString, ElementFactoryFn>();
  return *f;
}

// Generic Element used for namespaces without a registered factory.
class GenericElement final : public Element {
  DEFINE_WRAPPERTYPEINFO_AS(Element);

 public:
  GenericElement(Document& document, const QualifiedName& name) : Element(document, name) {}
};
}  // namespace

// Implemented by dom-event-interfaces in events/create_event.cpp.
RefPtr<Event> createEventForInterface(StringView interfaceName);

// --- ExecutionContext -----------------------------------------------------------------------

ExecutionContext::~ExecutionContext() = default;

void ExecutionContext::addContextDestroyedObserver(ContextDestroyedObserver* observer) {
  if (!observer || destroyed_) return;
  if (std::find(observers_.begin(), observers_.end(), observer) == observers_.end()) observers_.push_back(observer);
}

void ExecutionContext::removeContextDestroyedObserver(ContextDestroyedObserver* observer) {
  observers_.erase(std::remove(observers_.begin(), observers_.end(), observer), observers_.end());
}

void ExecutionContext::notifyContextDestroyed() {
  if (destroyed_) return;
  destroyed_ = true;
  taskGroup().cancelAll();
  timers().clearAll();
  std::vector<ContextDestroyedObserver*> observers;
  observers.swap(observers_);
  for (ContextDestroyedObserver* o : observers) o->contextDestroyed(*this);
}

void registerElementFactory(const AtomicString& namespaceURI, ElementFactoryFn factory) { factories()[namespaceURI] = std::move(factory); }

Document::Document(const Init& init)
    : ContainerNode(*this, NodeType::Document),
      TreeScope(*this, *this, nullptr),
      url_(init.url),
      type_(init.type),
      contentType_(init.contentType),
      host_(init.host),
      inertScripting_(init.inertScripting) {
  if (!url_.isValid()) url_ = url::URL::parse(std::string_view("about:blank"));
  updateOriginAndStorageKey();
}

Document::~Document() {
  notifyContextDestroyed();
  removeAllChildren();
  supplements_.clear();
  if (scriptHost_) scriptHost_->documentDetached(*this);
  // Timers and the fallback fetcher post to the fallback loop: drop them
  // first.
  timers_.reset();
  fallbackFetcher_.reset();
}

RefPtr<Document> Document::create(const Init& init) {
  initWellKnownNames();
  return adoptRef(new Document(init));
}

RefPtr<Document> Document::createHTML(const url::URL& url) {
  Init init;
  init.url = url;
  return create(init);
}

RefPtr<Node> Document::cloneNodeSelf(Document&) const {
  Init init;
  init.url = url_;
  init.type = type_;
  init.contentType = contentType_;
  RefPtr<Document> copy = create(init);
  copy->mode_ = mode_;
  copy->encoding_ = encoding_;
  return copy;
}

const url::URL& Document::baseURL() const {
  if (baseElementURL_.isValid()) return baseElementURL_;
  return url_;
}

void Document::setURL(const url::URL& url) {
  url_ = url;
  updateOriginAndStorageKey();
}

void Document::setOrigin(std::string origin) {
  origin_ = std::move(origin);
  if (url_.scheme() != "file") storageKey_ = origin_;
}

void Document::updateOriginAndStorageKey() {
  origin_ = url_.origin();
  // ARCHITECTURE.md §12: every file: document shares the storage key
  // "file://" (Chrome's behaviour for localStorage on file URLs).
  storageKey_ = url_.scheme() == "file" ? std::string("file://") : origin_;
}

bool Document::isSecureContext() const {
  // Secure Contexts §3.1 "potentially trustworthy URL" for a top-level
  // document: https/wss/file (Chrome treats file: as secure), about: (the
  // creator's context is inherited and assumed secure here), loopback hosts.
  const std::string& scheme = url_.scheme();
  if (scheme == "https" || scheme == "wss" || scheme == "file" || scheme == "about" || scheme == "chrome") return true;
  const std::string host = url_.hostname();
  if (host == "localhost" || host == "127.0.0.1" || host == "[::1]") return true;
  if (host.size() > 10 && host.compare(host.size() - 10, 10, ".localhost") == 0) return true;
  return false;
}

RefCountedBase* Document::supplement(const void* key) const {
  for (const auto& [k, data] : supplements_)
    if (k == key) return data.get();
  return nullptr;
}

void Document::setSupplement(const void* key, RefPtr<RefCountedBase> data) {
  for (auto it = supplements_.begin(); it != supplements_.end(); ++it)
    if (it->first == key) {
      if (data)
        it->second = std::move(data);
      else
        supplements_.erase(it);
      return;
    }
  if (data) supplements_.emplace_back(key, std::move(data));
}

DOMTimerManager& Document::timers() {
  if (!timers_) timers_ = std::make_unique<DOMTimerManager>(*this);
  return *timers_;
}

void Document::reportException(const String& message, const url::URL& url, int line, int column) {
  if (scriptHost_) scriptHost_->reportException(*this, message, url, line, column);
}
void Document::setBaseElementURL(const url::URL& url) { baseElementURL_ = url; }

bool Document::isSVGDocument() const {
  Element* root = documentElement();
  return root && root->isSVGElement();
}

void Document::setReadyState(DocumentReadyState s) {
  if (readyState_ == s) return;
  readyState_ = s;
  dispatchSimpleEvent(AtomicString("readystatechange"));
}

String Document::cookie(ExceptionState&) const {
  // Cookie-averse documents (no browsing context) have no cookies (HTML §3.1.3).
  if (host_) return String::fromUtf8(host_->fetcher().cookieJar().documentCookie(url_));
  return String::emptyString();
}
void Document::setCookie(const String& value, ExceptionState&) {
  if (host_) host_->fetcher().cookieJar().setDocumentCookie(url_, value.toUtf8());
}
String Document::lastModified() const { return String("01/01/1970 00:00:00"); }

Element* Document::titleElement() const {
  if (Element* root = documentElement(); root && root->isSVGElement()) {
    for (Element* e = ElementTraversal::firstChild(*root); e; e = ElementTraversal::nextSibling(*e))
      if (e->hasLocalName(AtomicString("title")) && e->isSVGElement()) return e;
    return nullptr;
  }
  for (Element* e = ElementTraversal::firstWithin(*this); e; e = ElementTraversal::next(*e))
    if (e->hasTagName(QualifiedName::html(html_names::kTitle))) return e;
  return nullptr;
}

String Document::title() const {
  Element* t = titleElement();
  if (!t) return String();
  // HTML: strip and collapse ASCII whitespace of the child text content.
  StringBuilder sb;
  bool pendingSpace = false;
  for (Node* c = t->firstChild(); c; c = c->nextSibling()) {
    if (!c->isTextNode()) continue;
    for (char16_t ch : static_cast<CharacterData*>(c)->data().view()) {
      if (isASCIIWhitespace(ch)) {
        pendingSpace = true;
      } else {
        if (pendingSpace && !sb.isEmpty()) sb.append(u' ');
        pendingSpace = false;
        sb.append(ch);
      }
    }
  }
  return sb.releaseString();
}

void Document::setTitle(const String& title) {
  Element* root = documentElement();
  if (!root) return;
  Element* t = titleElement();
  if (!t) {
    Element* h = head();
    if (!h) return;
    RefPtr<Element> created = createElement(QualifiedName::html(html_names::kTitle), false);
    h->appendChildInternal(created);
    t = created.get();
  }
  IgnoredExceptionState es;
  t->setTextContent(title, es);
}

String Document::dir() const {
  Element* root = documentElement();
  return root ? root->getAttribute(QualifiedName::attribute(attr_names::kDir)).string() : String();
}
void Document::setDir(const String& dir) {
  if (Element* root = documentElement()) root->setAttribute(QualifiedName::attribute(attr_names::kDir), AtomicString(dir));
}
void Document::setDesignMode(const String& v) { designMode_ = v.equalsIgnoringASCIICase(u"on"); }

void Document::setVisible(bool v) {
  if (visible_ == v) return;
  visible_ = v;
  dispatchSimpleEvent(AtomicString("visibilitychange"), true);
}

bool Document::hasFocus() const { return host_ && host_->hasFocus(); }

DocumentType* Document::doctype() const {
  for (Node* c = firstChild(); c; c = c->nextSibling())
    if (c->isDocumentTypeNode()) return static_cast<DocumentType*>(c);
  return nullptr;
}

Element* Document::documentElement() const { return firstElementChild(); }

Element* Document::body() const {
  Element* root = documentElement();
  if (!root || !root->hasTagName(QualifiedName::html(html_names::kHtml))) return nullptr;
  for (Element* e = ElementTraversal::firstChild(*root); e; e = ElementTraversal::nextSibling(*e))
    if (e->hasTagName(QualifiedName::html(html_names::kBody)) || e->hasTagName(QualifiedName::html(html_names::kFrameset))) return e;
  return nullptr;
}

void Document::setBody(RefPtr<Element> newBody, ExceptionState& es) {
  if (!newBody || !(newBody->hasTagName(QualifiedName::html(html_names::kBody)) || newBody->hasTagName(QualifiedName::html(html_names::kFrameset)))) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The new body element is of type '" + (newBody ? newBody->tagName() : String("null")) + "'. It must be either a 'BODY' or 'FRAMESET' element.");
    return;
  }
  Element* old = body();
  if (old == newBody.get()) return;
  if (old) {
    old->parentNode()->replaceChild(newBody, *old, es);
    return;
  }
  Element* root = documentElement();
  if (!root) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "No document element.");
    return;
  }
  root->appendChild(newBody, es);
}

Element* Document::head() const {
  Element* root = documentElement();
  if (!root || !root->hasTagName(QualifiedName::html(html_names::kHtml))) return nullptr;
  for (Element* e = ElementTraversal::firstChild(*root); e; e = ElementTraversal::nextSibling(*e))
    if (e->hasTagName(QualifiedName::html(html_names::kHead))) return e;
  return nullptr;
}

DOMImplementation& Document::implementation() {
  if (!implementation_) implementation_ = std::make_unique<DOMImplementation>(*this);
  return *implementation_;
}

Element* Document::scrollingElement() {
  if (inQuirksMode()) {
    Element* b = body();
    // CSSOM View: body unless it is "potentially scrollable"; approximation.
    return b;
  }
  return documentElement();
}

Element* Document::activeElement() const {
  if (focusedElement_ && focusedElement_->isConnected()) {
    Node* retargeted = retarget(*focusedElement_, *this);
    if (retargeted && retargeted->isElementNode()) return static_cast<Element*>(retargeted);
  }
  return body();
}

void Document::setFocusedElement(RefPtr<Element> element) {
  if (focusedElement_ == element) return;
  if (focusedElement_) focusedElement_->setFocused(false);
  focusedElement_ = std::move(element);
  if (focusedElement_) focusedElement_->setFocused(true);
}

void Document::setHoverElement(RefPtr<Element> element) {
  if (hoverElement_ == element) return;
  // Hover chain: ancestors of the hovered element are :hover too.
  for (Element* e = hoverElement_.get(); e; e = FlatTreeTraversal::parentElement(*e)) e->setHovered(false);
  hoverElement_ = std::move(element);
  for (Element* e = hoverElement_.get(); e; e = FlatTreeTraversal::parentElement(*e)) e->setHovered(true);
}

void Document::setActiveHoverElement(RefPtr<Element> element) {
  if (activeElement_ == element) return;
  for (Element* e = activeElement_.get(); e; e = FlatTreeTraversal::parentElement(*e)) e->setActive(false);
  activeElement_ = std::move(element);
  for (Element* e = activeElement_.get(); e; e = FlatTreeTraversal::parentElement(*e)) e->setActive(true);
}

void Document::setCSSTarget(RefPtr<Element> element) {
  if (cssTarget_ == element) return;
  if (cssTarget_ && renderingHost_) renderingHost_->pseudoStateChanged(*cssTarget_, PseudoState::Target);
  cssTarget_ = std::move(element);
  if (cssTarget_ && renderingHost_) renderingHost_->pseudoStateChanged(*cssTarget_, PseudoState::Target);
}

void Document::addToTopLayer(Element& element) {
  removeFromTopLayer(element);
  topLayer_.push_back(&element);
  element.setNeedsStyleRecalc(StyleChangeType::Reattach);
}

void Document::removeFromTopLayer(Element& element) {
  auto it = std::find_if(topLayer_.begin(), topLayer_.end(), [&](const RefPtr<Element>& e) { return e.get() == &element; });
  if (it != topLayer_.end()) {
    topLayer_.erase(it);
    element.setNeedsStyleRecalc(StyleChangeType::Reattach);
  }
}

// --- creation ---------------------------------------------------------------------------------------

namespace {
bool isValidElementLocalName(const AtomicString& name) {
  if (name.isEmpty()) return false;
  char16_t first = name[0];
  if (!(isASCIIAlpha(first) || first == '_' || first == ':' || first >= 0x80)) return false;
  for (size_t i = 1; i < name.length(); ++i) {
    char16_t c = name[i];
    if (!(isASCIIAlphanumeric(c) || c == '_' || c == ':' || c == '-' || c == '.' || c >= 0x80)) return false;
  }
  return true;
}
}  // namespace

RefPtr<Element> Document::createElement(const AtomicString& localName, ExceptionState& es) { return createElement(localName, AtomicString::null(), es); }

RefPtr<Element> Document::createElement(const AtomicString& localName, const AtomicString& isValue, ExceptionState& es) {
  if (!isValidElementLocalName(localName)) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The tag name provided ('" + localName.string() + "') is not a valid name.");
    return nullptr;
  }
  AtomicString name = isHTMLDocument() ? localName.toLowerASCII() : localName;
  AtomicString ns = (isHTMLDocument() || contentType_ == "application/xhtml+xml") ? ns_names::kHTML : AtomicString::null();
  return createElement(QualifiedName(AtomicString::null(), name, ns), false, isValue, true);
}

RefPtr<Element> Document::createElementNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, ExceptionState& es) {
  return createElementNS(namespaceURI, qualifiedName, AtomicString::null(), es);
}

RefPtr<Element> Document::createElementNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, const AtomicString& isValue,
                                          ExceptionState& es) {
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  AtomicString prefix, localName = qualifiedName;
  size_t colon = qualifiedName.string().find(u':');
  if (colon != StringView::npos) {
    prefix = AtomicString(qualifiedName.string().substring(0, colon));
    localName = AtomicString(qualifiedName.string().substring(colon + 1));
  }
  if (!isValidElementLocalName(localName) || (!prefix.isNull() && !isValidElementLocalName(prefix)) || localName.string().contains(u':')) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The qualified name provided ('" + qualifiedName.string() + "') contains the invalid character.");
    return nullptr;
  }
  if ((!prefix.isNull() && ns.isNull()) || (prefix == "xml" && ns != ns_names::kXML) ||
      ((qualifiedName == "xmlns" || prefix == "xmlns") != (ns == ns_names::kXMLNS))) {
    es.throwDOMException(DOMExceptionCode::NamespaceError, "The namespace URI provided ('" + namespaceURI.string() + "') is not valid for the qualified name provided ('" + qualifiedName.string() + "').");
    return nullptr;
  }
  return createElement(QualifiedName(prefix, localName, ns), false, isValue, true);
}

RefPtr<Element> Document::createElement(const QualifiedName& name, bool createdByParser, const AtomicString& isValue, bool synchronousCustomElements) {
  RefPtr<Element> element;
  // Custom element lookup (HTML "create an element" steps 4-6).
  if (customElements_ && name.isHTML()) {
    if (CustomElementDefinition* def = customElements_->lookup(name.namespaceURI(), name.localName(), isValue)) {
      if (synchronousCustomElements && !createdByParser) {
        ExceptionState es;
        element = def->constructor->createElement(*this, es);
        if (!element || es.hadException() || !element->hasTagName(name)) {
          element = nullptr;
        } else {
          element->setCustomElementState(Element::kCustom);
          element->setCustomElementDefinition(def);
          return element;
        }
      }
    }
  }
  auto it = factories().find(name.namespaceURI());
  if (it != factories().end()) element = it->second(*this, name, createdByParser);
  if (!element) element = adoptRef(new GenericElement(*this, name));
  element->setCreatedByParser(createdByParser);
  if (!isValue.isNull()) element->setIsValue(isValue);
  if (customElements_ && name.isHTML()) {
    if (CustomElementDefinition* def = customElements_->lookup(name.namespaceURI(), name.localName(), isValue)) {
      element->setCustomElementState(Element::kUndefined);
      CustomElementReactionQueue::enqueueUpgradeReaction(*element, *def);
    } else if (CustomElementRegistry::isValidCustomElementName(name.localName()) || !isValue.isNull()) {
      element->setCustomElementState(Element::kUndefined);
    }
  }
  return element;
}

RefPtr<DocumentFragment> Document::createDocumentFragment() { return DocumentFragment::create(*this); }
RefPtr<Text> Document::createTextNode(const String& data) { return Text::create(*this, data); }
RefPtr<CDATASection> Document::createCDATASection(const String& data, ExceptionState& es) {
  if (isHTMLDocument()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "This operation is not supported for HTML documents.");
    return nullptr;
  }
  if (data.contains(u"]]>")) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The data provided ('" + data + "') contains ']]>'.");
    return nullptr;
  }
  return CDATASection::create(*this, data);
}
RefPtr<Comment> Document::createComment(const String& data) { return Comment::create(*this, data); }
RefPtr<ProcessingInstruction> Document::createProcessingInstruction(const String& target, const String& data, ExceptionState& es) {
  if (!isValidElementLocalName(AtomicString(target))) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "Invalid target.");
    return nullptr;
  }
  if (data.contains(u"?>")) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The data provided ('" + data + "') contains '?>'.");
    return nullptr;
  }
  return ProcessingInstruction::create(*this, target, data);
}
RefPtr<Attr> Document::createAttribute(const AtomicString& localName, ExceptionState& es) {
  if (!isValidElementLocalName(localName)) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The localName provided ('" + localName.string() + "') contains an invalid character.");
    return nullptr;
  }
  AtomicString name = isHTMLDocument() ? localName.toLowerASCII() : localName;
  return Attr::create(*this, QualifiedName::attribute(name), AtomicString::empty());
}
RefPtr<Attr> Document::createAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, ExceptionState& es) {
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  AtomicString prefix, localName = qualifiedName;
  size_t colon = qualifiedName.string().find(u':');
  if (colon != StringView::npos) {
    prefix = AtomicString(qualifiedName.string().substring(0, colon));
    localName = AtomicString(qualifiedName.string().substring(colon + 1));
  }
  if (!isValidElementLocalName(localName)) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "Invalid qualified name.");
    return nullptr;
  }
  return Attr::create(*this, QualifiedName(prefix, localName, ns), AtomicString::empty());
}

RefPtr<Node> Document::importNode(Node& node, bool deep, ExceptionState& es) {
  if (node.isDocumentNode() || node.isShadowRoot()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The node provided is a document, which may not be imported.");
    return nullptr;
  }
  // Clone into this document: clone in its own document then adopt.
  RefPtr<Node> copy = node.cloneNode(deep, es);
  if (copy) adoptNodeInternal(*copy);
  return copy;
}

RefPtr<Node> Document::adoptNode(Node& node, ExceptionState& es) {
  if (node.isDocumentNode()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The node provided is of type 'DOCUMENT', which may not be adopted.");
    return nullptr;
  }
  if (node.isShadowRoot()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The node provided is a shadow root, which may not be adopted.");
    return nullptr;
  }
  if (node.isAttributeNode()) return &node;
  adoptNodeInternal(node);
  return &node;
}

void Document::adoptNodeInternal(Node& node) {
  if (&node.document() == this) return;
  Document& old = node.document();
  if (node.parentNode()) node.parentNode()->removeChildInternal(node, false);
  for (Node* n = &node; n; n = NodeTraversal::next(*n, &node)) {
    old.nodeDestroyed();
    n->document_ = this;
    n->treeScope_ = this;
    nodeCreated();
    if (n->isElementNode()) {
      auto* e = static_cast<Element*>(n);
      if (ShadowRoot* root = e->authorShadowRoot())
        for (Node* s = root; s; s = NodeTraversal::next(*s, root)) {
          old.nodeDestroyed();
          s->document_ = this;
          nodeCreated();
        }
      if (e->customElementState() == Element::kCustom) CustomElementReactionQueue::enqueueCallbackReaction(*e, "adoptedCallback", {});
    }
  }
}

RefPtr<Event> Document::createEvent(const String& interfaceName, ExceptionState& es) {
  // DOM §4.5 createEvent: the interface table lives in events/create_event.cpp.
  if (RefPtr<Event> event = createEventForInterface(interfaceName.view())) return event;
  es.throwDOMException(DOMExceptionCode::NotSupportedError, "The provided event type ('" + interfaceName + "') is invalid.");
  return nullptr;
}

RefPtr<Range> Document::createRange() { return Range::create(*this); }
RefPtr<NodeIterator> Document::createNodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter) {
  return makeRef<NodeIterator>(root, whatToShow, std::move(filter));
}
RefPtr<TreeWalker> Document::createTreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter) {
  return makeRef<TreeWalker>(root, whatToShow, std::move(filter));
}

// --- collections ------------------------------------------------------------------------------

RefPtr<HTMLCollection> Document::getElementsByName(const AtomicString& name) {
  return makeRef<HTMLCollection>(*this, CollectionType::Name, [name](const Element& e) {
    return e.isHTMLElement() && e.getAttribute(QualifiedName::attribute(attr_names::kName)) == name;
  });
}

namespace {
RefPtr<HTMLCollection> tagCollection(Document& doc, CollectionType type, std::initializer_list<const AtomicString*> tags, bool requireAttr = false,
                                     const AtomicString* attr = nullptr) {
  std::vector<AtomicString> names;
  for (const AtomicString* t : tags) names.push_back(*t);
  AtomicString attrName = attr ? *attr : AtomicString::null();
  return makeRef<HTMLCollection>(doc, type, [names, requireAttr, attrName](const Element& e) {
    if (!e.isHTMLElement()) return false;
    for (const AtomicString& n : names)
      if (e.localName() == n) return !requireAttr || e.hasAttribute(QualifiedName::attribute(attrName));
    return false;
  });
}
}  // namespace

RefPtr<HTMLCollection> Document::images() { return tagCollection(*this, CollectionType::DocumentImages, {&html_names::kImg}); }
RefPtr<HTMLCollection> Document::embeds() { return tagCollection(*this, CollectionType::DocumentEmbeds, {&html_names::kEmbed}); }
RefPtr<HTMLCollection> Document::plugins() { return embeds(); }
RefPtr<HTMLCollection> Document::links() {
  return tagCollection(*this, CollectionType::DocumentLinks, {&html_names::kA, &html_names::kArea}, true, &attr_names::kHref);
}
RefPtr<HTMLCollection> Document::forms() { return tagCollection(*this, CollectionType::DocumentForms, {&html_names::kForm}); }
RefPtr<HTMLCollection> Document::scripts() { return tagCollection(*this, CollectionType::DocumentScripts, {&html_names::kScript}); }
RefPtr<HTMLCollection> Document::anchors() { return tagCollection(*this, CollectionType::DocumentAnchors, {&html_names::kA}, true, &attr_names::kName); }
RefPtr<HTMLCollection> Document::applets() { return makeRef<HTMLCollection>(*this, CollectionType::DocumentApplets, [](const Element&) { return false; }); }
RefPtr<HTMLCollection> Document::all() { return makeRef<HTMLCollection>(*this, CollectionType::DocumentAll, [](const Element&) { return true; }); }

// --- hosts --------------------------------------------------------------------------------------

EventLoop& Document::eventLoop() {
  if (host_) return host_->eventLoop();
  if (!fallbackLoop_) fallbackLoop_ = std::make_unique<EventLoop>();
  return *fallbackLoop_;
}

loader::ResourceFetcher& Document::fetcher() {
  if (host_) return host_->fetcher();
  if (!fallbackFetcher_) fallbackFetcher_ = std::make_unique<loader::ResourceFetcher>(eventLoop());
  return *fallbackFetcher_;
}

void Document::setCustomElementRegistry(RefPtr<CustomElementRegistry> r) { customElements_ = std::move(r); }

void Document::attachRange(Range& range) { ranges_.insert(&range); }
void Document::detachRange(Range& range) { ranges_.erase(&range); }

Document& Document::ensureTemplateDocument() {
  if (isTemplateDocument_) return *this;
  if (!templateDocument_) {
    Init init;
    init.url = url::URL::parse(std::string_view("about:blank"));
    init.type = type_;
    init.inertScripting = true;
    templateDocument_ = create(init);
    templateDocument_->isTemplateDocument_ = true;
    templateDocument_->mode_ = mode_;
  }
  return *templateDocument_;
}

void Document::setStyleSheetsDirty(bool v) {
  styleSheetsDirty_ = v;
  if (v && renderingHost_) renderingHost_->styleSheetsChanged(*this);
  if (v && host_) host_->scheduleRenderingUpdate();
}

void Document::updateStyleAndLayoutIfNeeded() {
  if (host_) host_->updateStyleAndLayout();
}

void Document::removeScriptBlockingStyleSheet() {
  if (scriptBlockingStyleSheets_ > 0) --scriptBlockingStyleSheets_;
  if (scriptBlockingStyleSheets_ == 0 && !scriptBlockingSheetCallbacks_.empty()) {
    std::vector<std::function<void()>> callbacks;
    callbacks.swap(scriptBlockingSheetCallbacks_);
    for (auto& cb : callbacks)
      if (cb) cb();
  }
}

void Document::whenScriptBlockingStyleSheetsLoaded(std::function<void()> callback) {
  if (!callback) return;
  if (scriptBlockingStyleSheets_ == 0) {
    callback();
    return;
  }
  scriptBlockingSheetCallbacks_.push_back(std::move(callback));
}

void Document::removeRenderBlockingResource() {
  if (renderBlockingResources_ > 0) --renderBlockingResources_;
  if (renderBlockingResources_ == 0 && host_) host_->scheduleRenderingUpdate();
}

void Document::decrementLoadEventDelayCount() {
  if (loadEventDelayCount_ > 0) --loadEventDelayCount_;
  if (loadEventDelayCount_ == 0 && !parsing_ && fireLoad_ && !loadEventFinished_) {
    auto fire = std::move(fireLoad_);
    fireLoad_ = nullptr;
    fire();
  }
}

EventTarget* Document::eventParent(Event& event) {
  if (event.type() == "load") return nullptr;
  return windowEventTarget();
}

void Document::dispatchWindowEvent(const AtomicString& type) {
  if (EventTarget* w = windowEventTarget()) w->dispatchSimpleEvent(type);
}

void Document::finishedParsing() {
  parsing_ = false;
  setReadyState(DocumentReadyState::Interactive);
  RefPtr<Event> event = Event::create(AtomicString("DOMContentLoaded"), true, false);
  dispatchEvent(*event);
  if (host_) host_->didFinishParsing();
  if (loadEventDelayCount_ == 0 && fireLoad_) {
    auto fire = std::move(fireLoad_);
    fireLoad_ = nullptr;
    fire();
  }
}

void Document::traceJS(JSTracer& tracer) const { ContainerNode::traceJS(tracer); }

}  // namespace web::dom
