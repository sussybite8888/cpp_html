#include "dom/document.h"

#include <algorithm>
#include <atomic>
#include <unordered_map>

#include "base/log.h"
#include "base/string_utils.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/custom_elements.h"
#include "dom/document_type.h"
#include "dom/event.h"
#include "dom/events/create_event.h"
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
ElementFactoryFn& unknownElementFactory() {
  static auto* f = new ElementFactoryFn();
  return *f;
}

// Generic Element used for namespaces without a registered factory.
class GenericElement final : public Element {
  DEFINE_WRAPPERTYPEINFO_AS(Element);

 public:
  GenericElement(Document& document, const QualifiedName& name) : Element(document, name) {}
};
}  // namespace


// --- ExecutionContext -----------------------------------------------------------------------

ExecutionContext::~ExecutionContext() = default;

void ExecutionContext::addContextDestroyedObserver(ContextDestroyedObserver* observer) {
  if (!observer || destroyed_) return;
  if (std::find(observers_.begin(), observers_.end(), observer) == observers_.end()) observers_.push_back(observer);
}

void ExecutionContext::removeContextDestroyedObserver(ContextDestroyedObserver* observer) {
  observers_.erase(std::remove(observers_.begin(), observers_.end(), observer), observers_.end());
  // A notification in progress works through a private copy: an observer removed by an earlier callback
  // (an XHR keep-alive release, a fetch promise unpin destroying a Request) must not be called afterwards.
  for (ContextDestroyedObserver*& pending : notifying_)
    if (pending == observer) pending = nullptr;
}

void ExecutionContext::notifyContextDestroyed() {
  if (destroyed_) return;
  destroyed_ = true;
  taskGroup().cancelAll();
  timers().clearAll();
  // Index-based walk over the pending list: removeContextDestroyedObserver() nulls the entries of observers
  // destroyed meanwhile, and observers added meanwhile are refused (destroyed_ is set).
  notifying_.swap(observers_);
  for (size_t i = 0; i < notifying_.size(); ++i) {
    if (ContextDestroyedObserver* o = notifying_[i]) {
      notifying_[i] = nullptr;
      o->contextDestroyed(*this);
    }
  }
  notifying_.clear();
}

void registerElementFactory(const AtomicString& namespaceURI, ElementFactoryFn factory) { factories()[namespaceURI] = std::move(factory); }
void registerUnknownElementFactory(ElementFactoryFn factory) { unknownElementFactory() = std::move(factory); }

namespace {
std::atomic<size_t> gLiveDocuments{0};
}  // namespace

size_t Document::liveDocumentCount() { return gLiveDocuments.load(); }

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
  ++gLiveDocuments;
}

Document::~Document() {
  deleting_ = true;
  tearDown();
  --gLiveDocuments;
}

void Document::removedLastRef() {
  // A teardown in progress (or the destructor) owns the decision: a
  // reference taken and dropped during it lands here again.
  if (tearingDown_ || deleting_) return;
  if (nodeCount_ > 0) {
    tearDown();  // nodes referenced elsewhere survive, detached
    // A reference taken during the teardown and kept (resurrection) comes
    // back here on its release; live nodes delete on the last one's death.
    if (refCount() > 0 || nodeCount_ > 0) return;
  }
  deleting_ = true;
  delete this;
}

void Document::deleteIfUnreferenced() {
  if (refCount() > 0 || tearingDown_ || deleting_) return;
  deleting_ = true;
  delete this;
}

void Document::tearDown() {
  tearingDown_ = true;
  bool first = !tornDown_;
  tornDown_ = true;
  if (first) notifyContextDestroyed();
  nodeIterators_.clear();
  selection_ = nullptr;  // its range holds this document (a cycle while the selection is non-empty)
  if (customElements_) customElements_->setAssociatedDocument(nullptr);
  focusedElement_ = hoverElement_ = activeElement_ = cssTarget_ = fullscreenElement_ = currentScript_ = nullptr;
  hoverChain_.clear();
  activeChain_.clear();
  pendingRemovedFocus_.clear();
  topLayer_.clear();
  removeAllChildren();
  // After the teardown removals, which may have signalled slots or queued
  // disconnected reactions for this document's elements: drop both so no
  // global queue keeps an element of a dead document or a dead loop.
  discardSignalSlots(*this, fallbackLoop_.get());
  CustomElementReactionQueue::documentWillBeDestroyed(*this, fallbackLoop_.get());
  supplements_.clear();
  if (scriptHost_ && first) scriptHost_->documentDetached(*this);
  // Timers and the fallback fetcher post to the fallback loop: drop them
  // first.
  timers_.reset();
  fallbackFetcher_.reset();
  // A torn-down document's own loop is reachable only through its surviving
  // nodes: drop what is queued there (e.g. a mutation observer microtask,
  // whose agent-wide flag would otherwise stay set). Still tearingDown_, so
  // a node dying with a dropped task cannot delete this mid-teardown.
  if (fallbackLoop_) fallbackLoop_->clear();
  tearingDown_ = false;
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
  // DOM "clone a single node" for a document: encoding, content type, URL,
  // origin, type, mode and allow declarative shadow roots.
  copy->mode_ = mode_;
  copy->encoding_ = encoding_;
  copy->setOrigin(origin_);
  copy->allowDeclarativeShadowRoots_ = allowDeclarativeShadowRoots_;
  return copy;
}

void Document::setHost(DocumentHost* host) {
  DocumentHost* old = host_;
  host_ = host;
  if (old && !host) {
    notifyContextDestroyed();  // detached from its frame (ARCHITECTURE.md §6.10)
    selection_ = nullptr;      // the selection's range holds this document: release the cycle
  }
}

RefPtr<Selection> Document::getSelection() {
  // Selection API: document.getSelection() returns null when the document has no browsing context (no host: documents
  // from createHTMLDocument, DOMParser, template contents), like Chrome's TreeScope::GetSelection without a frame.
  // Otherwise one Selection per document, created on first use. Document -> Selection -> Range -> Document is a
  // reference cycle while the selection has a range; tearDown() and detaching from the frame break it.
  if (!host_ || tornDown_) return nullptr;
  if (!selection_) selection_ = adoptRef(new Selection(*this));
  return selection_;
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

Element* Document::activeElement() const { return activeElementForScope(); }

void Document::setFocusedElement(RefPtr<Element> element) {
  if (focusedElement_ == element) return;
  if (focusedElement_) focusedElement_->setFocused(false);
  focusedElement_ = std::move(element);
  if (focusedElement_) focusedElement_->setFocused(true);
}

namespace {

// CSS Selectors 4 §9.1-§9.2: an element is :hover (:active) when it or a flat-tree descendant is the designated element.
// The chain is recorded so that the bits come off exactly the elements they were put on, wherever DOM moves took them.
std::vector<RefPtr<Element>> flatTreeChain(Element* element) {
  std::vector<RefPtr<Element>> chain;
  for (Element* e = element; e && chain.size() < 4096; e = FlatTreeTraversal::parentElement(*e)) chain.push_back(e);
  return chain;
}

template <typename Set>
void replaceChain(std::vector<RefPtr<Element>>& chain, Element* element, Set set) {
  std::vector<RefPtr<Element>> next = flatTreeChain(element);
  std::vector<RefPtr<Element>> old = std::move(chain);
  chain = next;
  // Bits shared by both chains stay set (no invalidation churn); the rest of the old chain is cleared first.
  for (const RefPtr<Element>& e : old)
    if (std::find(next.begin(), next.end(), e) == next.end()) set(*e, false);
  for (const RefPtr<Element>& e : next) set(*e, true);
}

Document::FocusedElementRemovedHook gFocusedElementRemovedHook = nullptr;
Document::CurrentEventHooks* gCurrentEventHooks = nullptr;
Document::IndicatedElementHook gIndicatedElementHook = nullptr;

}  // namespace

void Document::setFocusedElementRemovedHook(FocusedElementRemovedHook hook) { gFocusedElementRemovedHook = hook; }
void Document::setCurrentEventHooks(CurrentEventHooks* hooks) { gCurrentEventHooks = hooks; }
void Document::setIndicatedElementHook(IndicatedElementHook hook) { gIndicatedElementHook = hook; }
Document::CurrentEventHooks* Document::currentEventHooks() { return gCurrentEventHooks; }

void Document::setHoverElement(RefPtr<Element> element) {
  if (hoverElement_ == element && (!element || (!hoverChain_.empty() && hoverChain_.front() == element))) return;
  hoverElement_ = element;
  replaceChain(hoverChain_, element.get(), [](Element& e, bool v) { e.setHovered(v); });
}

void Document::setActiveHoverElement(RefPtr<Element> element) {
  if (activeElement_ == element && (!element || (!activeChain_.empty() && activeChain_.front() == element))) return;
  activeElement_ = element;
  replaceChain(activeChain_, element.get(), [](Element& e, bool v) { e.setActive(v); });
}

// Runs inside the DOM's insert/remove algorithms (incrementTreeVersion), so it only records what changed: no style
// invalidation and no script here. The focused element is dropped at once (HTML §6.6.4 "focus fixup": the document's
// focused area becomes its viewport), the rest waits for a microtask.
void Document::checkInteractionTargetsConnected() {
  auto gone = [](const RefPtr<Element>& e) { return e && !e->isConnected(); };
  if (!host_ || tearingDown_) {
    // A document without a browsing context has no focus to fix up (HTML §6.6.4 runs for a navigable's documents) and
    // no script to tell: the designation stays, and hover and active settle now.
    if (gone(hoverElement_)) setHoverElement(nullptr);
    if (gone(activeElement_)) setActiveHoverElement(nullptr);
    return;
  }
  RefPtr<Element> removedFocus;
  if (gone(focusedElement_)) removedFocus = std::move(focusedElement_);
  if (!removedFocus && !gone(hoverElement_) && !gone(activeElement_)) return;
  if (removedFocus) pendingRemovedFocus_.push_back(std::move(removedFocus));
  if (interactionRepairQueued_) return;
  interactionRepairQueued_ = true;
  RefPtr<Document> keep(this);
  eventLoop().queueMicrotask([keep] {
    keep->interactionRepairQueued_ = false;
    std::vector<WrapperRef<Element>> removed = std::move(keep->pendingRemovedFocus_);
    keep->pendingRemovedFocus_.clear();
    for (WrapperRef<Element>& e : removed) keep->repairInteractionChains(e.refPtr());
    if (removed.empty()) keep->repairInteractionChains(nullptr);
  });
}

void Document::repairInteractionChains(RefPtr<Element> removedFocus) {
  // Blink's HoveredElementDetached: the state moves to the nearest element of the recorded chain still in the document;
  // the elements that left lose their bits.
  auto repair = [](RefPtr<Element>& designated, std::vector<RefPtr<Element>>& chain, auto set) {
    if (!designated || designated->isConnected()) return;
    size_t i = 0;
    for (; i < chain.size() && !chain[i]->isConnected(); ++i) set(*chain[i], false);
    chain.erase(chain.begin(), chain.begin() + static_cast<long>(i));
    designated = chain.empty() ? nullptr : chain.front();
  };
  repair(hoverElement_, hoverChain_, [](Element& e, bool v) { e.setHovered(v); });
  repair(activeElement_, activeChain_, [](Element& e, bool v) { e.setActive(v); });
  if (!removedFocus) return;
  if (focusedElement_ != removedFocus) removedFocus->setFocused(false);
  if (gFocusedElementRemovedHook && host_) gFocusedElementRemovedHook(*this, *removedFocus);
}

void Document::setCSSTarget(RefPtr<Element> element) {
  if (cssTarget_ == element) return;
  if (cssTarget_ && renderingHost_) renderingHost_->pseudoStateChanged(*cssTarget_, PseudoState::Target);
  cssTarget_ = std::move(element);
  if (cssTarget_ && renderingHost_) renderingHost_->pseudoStateChanged(*cssTarget_, PseudoState::Target);
  if (cssTarget_ && host_ && gIndicatedElementHook) {
    RefPtr<Element> target = cssTarget_;
    gIndicatedElementHook(*this, *target);
  }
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

RefPtr<Element> Document::createElement(const AtomicString& localName, ExceptionState& es) { return createElement(localName, AtomicString::null(), es); }

RefPtr<Element> Document::createElement(const AtomicString& localName, const AtomicString& isValue, ExceptionState& es) {
  // DOM §4.5 createElement().
  if (!isValidElementLocalName(localName.view())) {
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
  // DOM §4.5 "internal createElementNS steps".
  std::optional<QualifiedName> q = validateAndExtract(namespaceURI, qualifiedName, true, es);
  if (!q) return nullptr;
  return createElement(*q, false, isValue, true);
}

namespace {
RefPtr<Element> createFromFactory(Document& doc, const QualifiedName& name, bool createdByParser, bool unknown = false) {
  // DOM "element interface" for (localName, namespace).
  RefPtr<Element> element;
  if (unknown && unknownElementFactory()) element = unknownElementFactory()(doc, name, createdByParser);
  auto it = factories().find(name.namespaceURI());
  if (!element && it != factories().end()) element = it->second(doc, name, createdByParser);
  if (!element) element = adoptRef(new GenericElement(doc, name));
  element->setCreatedByParser(createdByParser);
  return element;
}
}  // namespace

RefPtr<Element> Document::createElement(const QualifiedName& name, bool createdByParser, const AtomicString& isValue, bool synchronousCustomElements) {
  // DOM §4.9 "create an element".
  CustomElementDefinition* def = lookupCustomElementDefinition(*this, name.namespaceURI(), name.localName(), isValue);
  if (def && def->isCustomizedBuiltIn()) {
    RefPtr<Element> result = createFromFactory(*this, name, createdByParser);
    result->setCustomElementState(Element::kUndefined);
    result->setIsValue(isValue);
    if (synchronousCustomElements)
      upgradeElement(*result, *def);
    else
      CustomElementReactionQueue::enqueueUpgradeReaction(*result, *def);
    return result;
  }
  if (def) {
    if (synchronousCustomElements) {
      // Step 6.1: construct synchronously; any failure reports and yields a
      // "failed" HTMLUnknownElement (behaviors.chrome.json "failedCreate").
      RefPtr<CustomElementDefinition> keep(def);
      ExceptionState es;
      RefPtr<Element> result = def->constructor ? def->constructor->createElement(*this, es) : nullptr;
      const char* error = nullptr;
      if (!es.hadException()) {
        if (!result) error = "The custom element constructor did not return an element.";
        else if (!result->namespaceURI().isNull() && result->namespaceURI() != ns_names::kHTML) error = "The result must be an HTML element.";
        else if (result->hasAttributes()) error = "The result must not have attributes";
        else if (result->hasChildNodes()) error = "The result must not have children";
        else if (result->parentNode()) error = "The result must not have a parent";
        else if (&result->document() != this) error = "The result must be in the same document";
        else if (result->localName() != name.localName()) error = "The result must have the same localName";
        if (error) es.throwDOMException(DOMExceptionCode::NotSupportedError, error);
      }
      if (!es.hadException()) {
        if (!(result->prefix() == name.prefix())) result->tagName_ = QualifiedName(name.prefix(), result->localName(), result->namespaceURI());
        result->setIsValue(AtomicString::null());
        return result;
      }
      RefPtr<Element> failed = createFromFactory(*this, name, createdByParser, true);
      if (def->constructor) def->constructor->reportException(*failed, es);
      failed->setCustomElementState(Element::kFailed);
      return failed;
    }
    RefPtr<Element> result = createFromFactory(*this, name, createdByParser);
    result->setCustomElementState(Element::kUndefined);
    CustomElementReactionQueue::enqueueUpgradeReaction(*result, *def);
    return result;
  }
  RefPtr<Element> result = createFromFactory(*this, name, createdByParser);
  if (!isValue.isNull()) result->setIsValue(isValue);
  if (name.isHTML() && (CustomElementRegistry::isValidCustomElementName(name.localName()) || !isValue.isNull()))
    result->setCustomElementState(Element::kUndefined);
  return result;
}

RefPtr<Element> Document::createElementForHTMLConstructor(CustomElementDefinition& definition) {
  // HTML §3.2.3 step 10: a new element, state "custom", definition set.
  RefPtr<Element> element = createFromFactory(*this, QualifiedName::html(definition.localName), false);
  element->setCustomElementDefinition(&definition);
  element->setCustomElementState(Element::kCustom);
  if (definition.isCustomizedBuiltIn()) element->setIsValue(definition.name);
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
  // DOM §4.5: the target must match the XML Name production.
  if (!isXMLName(target.view())) {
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
  // DOM §4.5 createAttribute().
  if (!isValidAttributeLocalName(localName.view())) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "The localName provided ('" + localName.string() + "') contains an invalid character.");
    return nullptr;
  }
  AtomicString name = isHTMLDocument() ? localName.toLowerASCII() : localName;
  return Attr::create(*this, QualifiedName::attribute(name), AtomicString::empty());
}

RefPtr<Attr> Document::createAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, ExceptionState& es) {
  // DOM §4.5 createAttributeNS().
  std::optional<QualifiedName> q = validateAndExtract(namespaceURI, qualifiedName, false, es);
  if (!q) return nullptr;
  return Attr::create(*this, *q, AtomicString::empty());
}

RefPtr<Node> Document::importNode(Node& node, bool deep, ExceptionState& es) {
  // DOM §4.5 importNode(): clone into this document.
  if (node.isDocumentNode() || node.isShadowRoot()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The node provided is a document or shadow root, which may not be imported.");
    return nullptr;
  }
  return node.cloneNodeInto(*this, deep, es);
}

RefPtr<Node> Document::adoptNode(Node& node, ExceptionState& es) {
  // DOM §4.5 adoptNode().
  if (node.isDocumentNode()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The node provided is of type 'DOCUMENT', which may not be adopted.");
    return nullptr;
  }
  if (node.isShadowRoot()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The node provided is a shadow root, which may not be adopted.");
    return nullptr;
  }
  if (node.isDocumentFragment() && static_cast<DocumentFragment&>(node).fragmentHost()) return &node;
  adoptNodeInternal(node);
  return &node;
}

void Document::adoptNodeInternal(Node& node) {
  // DOM §4.5 "adopt".
  RefPtr<Node> keep(&node);
  Document& old = node.document();
  if (node.parentNode()) node.parentNode()->removeChildInternal(node, false);
  if (&old == this) return;
  RefPtr<Document> keepOld(&old);
  std::vector<RefPtr<Node>> moved;
  for (Node* n = &node; n; n = ShadowIncludingTraversal::next(*n, &node)) {
    moved.push_back(n);
    old.nodeDestroyed();
    n->document_ = this;
    nodeCreated();
    if (n->isShadowRoot()) static_cast<ShadowRoot*>(n)->setScopeDocument(*this);
    else if (!n->isInShadowTree()) n->treeScope_ = this;
    if (n->isElementNode())
      for (const Attribute& a : static_cast<Element*>(n)->attributes())
        if (Attr* attr = static_cast<Element*>(n)->attrNodeFor(a.name); attr && attr->document_ != this) {
          old.nodeDestroyed();
          attr->document_ = this;
          nodeCreated();
        }
  }
  if (node.isAttributeNode() && node.document_ != this) {
    old.nodeDestroyed();
    node.document_ = this;
    nodeCreated();
  }
  for (auto& n : moved)
    if (n->isElementNode() && n->customElementState() == Element::kCustom)
      CustomElementReactionQueue::enqueueCallbackReaction(static_cast<Element&>(*n), "adoptedCallback",
                                                          std::vector<CustomElementCallbackArg>{RefPtr<Node>(&old), RefPtr<Node>(this)});
  for (auto& n : moved) n->didMoveToNewDocument(old);
  web::notifyWrapperOwnerChanged(node);
}

RefPtr<Event> Document::createEvent(const String& interfaceName, ExceptionState& es) {
  // DOM §4.5 createEvent: the interface table lives in events/create_event.cpp.
  if (RefPtr<Event> event = createEventForInterface(interfaceName.view())) {
    // DOM §4.5 createEvent(): type "", isTrusted false, initialized flag unset.
    event->initEvent(AtomicString::empty(), false, false);
    event->setInitializedFlag(false);
    return event;
  }
  es.throwDOMException(DOMExceptionCode::NotSupportedError, "The provided event type ('" + interfaceName + "') is invalid.");
  return nullptr;
}

RefPtr<Range> Document::createRange() { return Range::create(*this); }
RefPtr<NodeIterator> Document::createNodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter) {
  // Registered with the root's node document for the pre-removing steps.
  auto it = makeRef<NodeIterator>(root, whatToShow, std::move(filter));
  Document& owner = root.isDocumentNode() ? static_cast<Document&>(root) : root.document();
  owner.forEachNodeIterator([](NodeIterator&) {});  // prunes dead entries
  owner.nodeIterators_.push_back(it);
  return it;
}

void Document::forEachNodeIterator(const std::function<void(NodeIterator&)>& fn) {
  if (nodeIterators_.empty()) return;
  // Only this registry references an iterator with one ref: nobody can observe it.
  nodeIterators_.erase(std::remove_if(nodeIterators_.begin(), nodeIterators_.end(), [](const RefPtr<NodeIterator>& i) { return i->hasOneRef(); }),
                       nodeIterators_.end());
  std::vector<RefPtr<NodeIterator>> copy = nodeIterators_;
  for (auto& i : copy) fn(*i);
}
RefPtr<TreeWalker> Document::createTreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter) {
  return makeRef<TreeWalker>(root, whatToShow, std::move(filter));
}

// --- collections ------------------------------------------------------------------------------

RefPtr<NodeList> Document::getElementsByName(const AtomicString& name) {
  // HTML §3.1.5 getElementsByName(): a live NodeList of HTML elements whose
  // name attribute is name (cached per name, as Chrome).
  constexpr uint8_t kType = static_cast<uint8_t>(CollectionType::Name);
  if (auto* existing = cachedCollection(kType, name, AtomicString::null())) return static_cast<LiveNodeList*>(existing);
  return makeRef<LiveNodeList>(*this, [name](const Element& e) {
    return e.namespaceURI() == ns_names::kHTML && e.getAttribute(QualifiedName::attribute(attr_names::kName)) == name;
  }, kType, name);
}

namespace {
RefPtr<HTMLCollection> tagCollection(Document& doc, CollectionType type, std::initializer_list<const AtomicString*> tags, const AtomicString* attr = nullptr) {
  // HTML §3.1.5 document collections ([SameObject] in Chrome: cached).
  if (auto* existing = doc.cachedCollection(static_cast<uint8_t>(type), AtomicString::null(), AtomicString::null()))
    return static_cast<HTMLCollection*>(existing);
  std::vector<AtomicString> names;
  for (const AtomicString* t : tags) names.push_back(*t);
  AtomicString attrName = attr ? *attr : AtomicString::null();
  auto collection = makeRef<HTMLCollection>(doc, type, [names, attrName](const Element& e) {
    if (e.namespaceURI() != ns_names::kHTML) return false;
    for (const AtomicString& n : names)
      if (e.localName() == n) return attrName.isNull() || e.hasAttribute(QualifiedName::attribute(attrName));
    return false;
  });
  collection->setCacheKey(AtomicString::null(), AtomicString::null());
  return collection;
}
}  // namespace

RefPtr<HTMLCollection> Document::images() { return tagCollection(*this, CollectionType::DocumentImages, {&html_names::kImg}); }
RefPtr<HTMLCollection> Document::embeds() { return tagCollection(*this, CollectionType::DocumentEmbeds, {&html_names::kEmbed}); }
RefPtr<HTMLCollection> Document::plugins() { return embeds(); }
RefPtr<HTMLCollection> Document::links() { return tagCollection(*this, CollectionType::DocumentLinks, {&html_names::kA, &html_names::kArea}, &attr_names::kHref); }
RefPtr<HTMLCollection> Document::forms() { return tagCollection(*this, CollectionType::DocumentForms, {&html_names::kForm}); }
RefPtr<HTMLCollection> Document::scripts() { return tagCollection(*this, CollectionType::DocumentScripts, {&html_names::kScript}); }
RefPtr<HTMLCollection> Document::anchors() { return tagCollection(*this, CollectionType::DocumentAnchors, {&html_names::kA}, &attr_names::kName); }
RefPtr<HTMLCollection> Document::applets() { return tagCollection(*this, CollectionType::DocumentApplets, {}); }
RefPtr<HTMLCollection> Document::all() {
  if (auto* existing = cachedCollection(static_cast<uint8_t>(CollectionType::DocumentAll), AtomicString::null(), AtomicString::null()))
    return static_cast<HTMLCollection*>(existing);
  auto collection = makeRef<HTMLCollection>(*this, CollectionType::DocumentAll, [](const Element&) { return true; });
  collection->setCacheKey(AtomicString::null(), AtomicString::null());
  return collection;
}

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

void Document::setCustomElementRegistry(RefPtr<CustomElementRegistry> r) {
  if (customElements_) customElements_->setAssociatedDocument(nullptr);
  customElements_ = std::move(r);
  if (customElements_) customElements_->setAssociatedDocument(this);
}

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
