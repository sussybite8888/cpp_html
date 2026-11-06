#include "dom/element.h"

#include <algorithm>

#include "base/string_utils.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

class ElementRareData {
 public:
  RefPtr<ShadowRoot> shadowRoot, uaShadowRoot;
  RefPtr<DOMTokenList> classList, partList;
  RefPtr<NamedNodeMap> attributesMap;
  std::vector<RefPtr<Attr>> attrNodes;
  std::vector<AtomicString> classNames;
  bool classNamesDirty = true;
  RefPtr<CustomElementDefinition> definition;
  AtomicString isValue;
  CustomElementReactionQueueData reactions;
  RefPtr<ElementInternals> internals;
  // Slot state (DOM §4.2.2.1): assigned nodes and manually assigned nodes.
  // The nodes point back (Node::assignedSlotInternal/manualSlotAssignment);
  // whichever side dies first clears the other.
  std::vector<Node*> assignedNodes, manualNodes;
  // Pseudo-element data keyed by PseudoKey, stored as the canonical chain
  // (outermost pseudo first) so stored keys never borrow caller memory.
  struct PseudoEntry {
    std::vector<std::pair<PseudoId, AtomicString>> chain;
    std::shared_ptr<const style::ComputedStyle> style;
    layout::LayoutObject* layoutObject = nullptr;
  };
  std::vector<PseudoEntry> pseudoEntries;
  RefPtr<RefCountedBase> animationData, inlineStyle;
};

Element::Element(Document& document, const QualifiedName& tagName) : ContainerNode(document, NodeType::Element), tagName_(tagName) {}

Element::~Element() {
  if (!rareData_) return;
  // Attr nodes that outlive the element keep their value (DOM §4.9.2).
  for (auto& attr : rareData_->attrNodes) attr->setOwnerElement(nullptr, attr->value());
  for (Node* n : std::vector<Node*>(rareData_->assignedNodes))
    if (n->assignedSlotInternal() == this) n->setAssignedSlotInternal(nullptr);
  for (Node* n : std::vector<Node*>(rareData_->manualNodes)) n->setManualSlotAssignment(nullptr);
  for (ShadowRoot* root : {rareData_->shadowRoot.get(), rareData_->uaShadowRoot.get()})
    if (root) root->hostDestroyed();
  if (rareData_->internals) rareData_->internals->elementDestroyed();
}

ElementRareData& Element::ensureRareData() {
  if (!rareData_) rareData_ = std::make_unique<ElementRareData>();
  return *rareData_;
}

String Element::tagName() const {
  // DOM §4.9 "HTML-uppercased qualified name".
  if (tagName_.isHTML() && document().isHTMLDocument()) return tagName_.toString().toUpperASCII();
  return tagName_.toString();
}

// --- attributes (DOM §4.9.1-§4.9.2) ---------------------------------------------------------

const Attribute* Element::findAttribute(const QualifiedName& name) const {
  for (const Attribute& a : attributes_)
    if (a.matches(name)) return &a;
  return nullptr;
}
Attribute* Element::findAttribute(const QualifiedName& name) {
  for (Attribute& a : attributes_)
    if (a.matches(name)) return &a;
  return nullptr;
}
size_t Element::attributeIndex(const QualifiedName& name) const {
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].matches(name)) return i;
  return std::string::npos;
}

size_t Element::attributeIndexByQualifiedName(const AtomicString& qualifiedName) const {
  // DOM "get an attribute by name": lowercase for HTML elements in HTML documents.
  bool lower = tagName_.isHTML() && document().isHTMLDocument();
  AtomicString name = lower ? qualifiedName.toLowerASCII() : qualifiedName;
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].name.matchesQualifiedName(name.view())) return i;
  return std::string::npos;
}

const Attribute* Element::findAttributeByQualifiedName(const AtomicString& qualifiedName) const {
  size_t i = attributeIndexByQualifiedName(qualifiedName);
  return i == std::string::npos ? nullptr : &attributes_[i];
}

bool Element::hasAttribute(const AtomicString& qualifiedName) const { return findAttributeByQualifiedName(qualifiedName) != nullptr; }

const AtomicString& Element::getAttribute(const QualifiedName& name) const {
  const Attribute* a = findAttribute(name);
  return a ? a->value : AtomicString::null();
}

const AtomicString& Element::getAttribute(const AtomicString& qualifiedName) const {
  const Attribute* a = findAttributeByQualifiedName(qualifiedName);
  return a ? a->value : AtomicString::null();
}

const AtomicString& Element::getAttributeNS(const AtomicString& namespaceURI, const AtomicString& localName) const {
  return getAttribute(QualifiedName(AtomicString::null(), localName, namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI));
}

const AtomicString& Element::classAttribute() const { return getAttribute(QualifiedName::attribute(attr_names::kClass)); }
const AtomicString& Element::slotAttribute() const { return getAttribute(QualifiedName::attribute(attr_names::kSlot)); }
bool Element::hasClass() const { return !classAttribute().isEmpty(); }

namespace {
Element::InlineStyleAttributeHook gInlineStyleHook = nullptr;
// DOM section 3.? "class": the attribute split on ASCII whitespace into a set (first occurrence order).
void splitClassTokens(const AtomicString& value, std::vector<AtomicString>& out) {
  out.clear();
  for (const String& s : value.string().splitOnWhitespace()) {
    AtomicString token(s);
    if (std::find(out.begin(), out.end(), token) == out.end()) out.push_back(token);
  }
}
}  // namespace

const std::vector<AtomicString>& Element::classNames() const {
  static const std::vector<AtomicString> empty;
  if (!rareData_ || rareData_->classNamesDirty) {
    const AtomicString& cls = classAttribute();
    if (cls.isEmpty() && !rareData_) return empty;
    ElementRareData& rd = const_cast<Element*>(this)->ensureRareData();
    splitClassTokens(cls, rd.classNames);
    rd.classNamesDirty = false;
  }
  return rareData_->classNames;
}

void Element::setAttribute(const QualifiedName& name, const AtomicString& value) {
  // DOM "set an attribute value" (no validation; prefix kept when changing).
  size_t i = attributeIndex(name);
  if (i != std::string::npos)
    setAttributeInternal(i, value, AttributeModification::Reason::Directly);
  else
    appendAttributeInternal(name, value, AttributeModification::Reason::Directly);
}

void Element::setAttribute(const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es) {
  // DOM §4.9 setAttribute().
  if (!isValidAttributeLocalName(qualifiedName.view())) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "'" + qualifiedName.string() + "' is not a valid attribute name.");
    return;
  }
  size_t i = attributeIndexByQualifiedName(qualifiedName);
  if (i != std::string::npos) {
    setAttributeInternal(i, value, AttributeModification::Reason::Directly);
    return;
  }
  bool lower = tagName_.isHTML() && document().isHTMLDocument();
  appendAttributeInternal(QualifiedName::attribute(lower ? qualifiedName.toLowerASCII() : qualifiedName), value, AttributeModification::Reason::Directly);
}

void Element::setAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es) {
  // DOM §4.9 setAttributeNS(): validate and extract, then set an attribute value.
  std::optional<QualifiedName> q = validateAndExtract(namespaceURI, qualifiedName, false, es);
  if (!q) return;
  size_t i = attributeIndex(*q);
  if (i != std::string::npos)
    setAttributeInternal(i, value, AttributeModification::Reason::Directly);
  else
    appendAttributeInternal(*q, value, AttributeModification::Reason::Directly);
}

void Element::removeAttribute(const QualifiedName& name) {
  size_t i = attributeIndex(name);
  if (i != std::string::npos) removeAttributeInternal(i, AttributeModification::Reason::Directly);
}

void Element::removeAttribute(const AtomicString& qualifiedName) {
  // DOM "remove an attribute by name".
  size_t i = attributeIndexByQualifiedName(qualifiedName);
  if (i != std::string::npos) removeAttributeInternal(i, AttributeModification::Reason::Directly);
}

void Element::removeAttributeNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  removeAttribute(QualifiedName(AtomicString::null(), localName, namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI));
}

bool Element::toggleAttribute(const AtomicString& qualifiedName, std::optional<bool> force, ExceptionState& es) {
  // DOM §4.9 toggleAttribute().
  if (!isValidAttributeLocalName(qualifiedName.view())) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "'" + qualifiedName.string() + "' is not a valid attribute name.");
    return false;
  }
  size_t i = attributeIndexByQualifiedName(qualifiedName);
  if (i == std::string::npos) {
    if (force.has_value() && !*force) return false;
    bool lower = tagName_.isHTML() && document().isHTMLDocument();
    appendAttributeInternal(QualifiedName::attribute(lower ? qualifiedName.toLowerASCII() : qualifiedName), AtomicString::empty(),
                            AttributeModification::Reason::Directly);
    return true;
  }
  if (!force.has_value() || !*force) {
    removeAttributeInternal(i, AttributeModification::Reason::Directly);
    return false;
  }
  return true;
}

std::vector<String> Element::getAttributeNames() const {
  std::vector<String> out;
  for (const Attribute& a : attributes_) out.push_back(a.name.toString());
  return out;
}

Attr* Element::attrNodeFor(const QualifiedName& name) {
  const Attribute* a = findAttribute(name);
  if (!a) return nullptr;
  ElementRareData& rd = ensureRareData();
  for (auto& attr : rd.attrNodes)
    if (attr->qualifiedName() == a->name) return attr.get();
  rd.attrNodes.push_back(Attr::createForElement(*this, a->name));
  return rd.attrNodes.back().get();
}

Attr* Element::getAttributeNode(const AtomicString& qualifiedName) {
  const Attribute* a = findAttributeByQualifiedName(qualifiedName);
  return a ? attrNodeFor(a->name) : nullptr;
}

Attr* Element::getAttributeNodeNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  return attrNodeFor(QualifiedName(AtomicString::null(), localName, namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI));
}

RefPtr<Attr> Element::setAttributeNode(Attr& attr, ExceptionState& es) { return setAttributeNodeInternal(attr, es); }

RefPtr<Attr> Element::setAttributeNodeInternal(Attr& attr, ExceptionState& es) {
  // DOM §4.9 "set an attribute".
  if (attr.ownerElement() && attr.ownerElement() != this) {
    es.throwDOMException(DOMExceptionCode::InUseAttributeError, "The attribute is in use.");
    return nullptr;
  }
  RefPtr<Attr> keep(&attr);
  size_t i = attributeIndex(attr.qualifiedName());
  if (i == std::string::npos) {
    AtomicString value = attr.value();
    attr.setOwnerElement(this, value);
    ensureRareData().attrNodes.push_back(keep);
    appendAttributeInternal(attr.qualifiedName(), value, AttributeModification::Reason::Directly);
    return nullptr;
  }
  RefPtr<Attr> old = attrNodeFor(attributes_[i].name);
  if (old == &attr) return keep;
  // "replace an attribute": oldAttr leaves, attr takes its place in the list.
  AtomicString oldValue = attributes_[i].value, newValue = attr.value();
  MutationObserver::queueAttributeRecord(*this, attributes_[i].name, oldValue);
  ElementRareData& rd = ensureRareData();
  rd.attrNodes.erase(std::remove(rd.attrNodes.begin(), rd.attrNodes.end(), old), rd.attrNodes.end());
  old->setOwnerElement(nullptr, oldValue);
  attributes_[i] = {attr.qualifiedName(), newValue};
  attr.setOwnerElement(this, newValue);
  rd.attrNodes.push_back(keep);
  didModifyAttribute(attributes_[i].name, oldValue, newValue, AttributeModification::Reason::Directly);
  return old;
}

RefPtr<Attr> Element::removeAttributeNode(Attr& attr, ExceptionState& es) {
  // DOM §4.9 removeAttributeNode().
  size_t i = attributeIndex(attr.qualifiedName());
  if (attr.ownerElement() != this || i == std::string::npos) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The attribute is not owned by this element.");
    return nullptr;
  }
  RefPtr<Attr> keep(&attr);
  removeAttributeInternal(i, AttributeModification::Reason::Directly);
  return keep;
}

NamedNodeMap* Element::attributesMap() {
  ElementRareData& rd = ensureRareData();
  if (!rd.attributesMap) rd.attributesMap = makeRef<NamedNodeMap>(*this);
  return rd.attributesMap.get();
}

void Element::setBooleanAttribute(const QualifiedName& name, bool value) {
  if (value)
    setAttribute(name, AtomicString::empty());
  else
    removeAttribute(name);
}

int Element::integerAttribute(const QualifiedName& name, int defaultValue) const {
  const AtomicString& v = getAttribute(name);
  if (v.isNull()) return defaultValue;
  return parseHTMLInteger(v.view()).value_or(defaultValue);
}

unsigned Element::unsignedIntegerAttribute(const QualifiedName& name, unsigned defaultValue) const {
  const AtomicString& v = getAttribute(name);
  if (v.isNull()) return defaultValue;
  return parseHTMLNonNegativeInteger(v.view()).value_or(defaultValue);
}

void Element::setIntegerAttribute(const QualifiedName& name, int value) { setAttribute(name, AtomicString(String::number(value))); }

String Element::urlAttribute(const QualifiedName& name) const {
  const AtomicString& v = getAttribute(name);
  if (v.isNull()) return String();
  const url::URL& base = document().baseURL();
  url::URL resolved = url::URL::parse(v.string().stripWhitespace().view(), &base);
  return resolved.isValid() ? resolved.toString() : v.string();
}

void Element::parserSetAttributes(std::vector<Attribute> attributes) {
  // HTML "create an element for a token" step 10: append each attribute.
  // The element is not in a tree yet, so only the attribute change steps
  // and (for a synchronously constructed custom element) reactions run.
  for (Attribute& a : attributes)
    if (attributeIndex(a.name) == std::string::npos) appendAttributeInternal(a.name, a.value, AttributeModification::Reason::ByParser);
}

void Element::setAttributeInternal(size_t index, const AtomicString& value, AttributeModification::Reason reason) {
  // DOM "change an attribute".
  Attribute& attr = attributes_[index];
  AtomicString oldValue = attr.value;
  QualifiedName name = attr.name;
  MutationObserver::queueAttributeRecord(*this, name, oldValue);
  attr.value = value;
  didModifyAttribute(name, oldValue, value, reason);
}

void Element::appendAttributeInternal(const QualifiedName& name, const AtomicString& value, AttributeModification::Reason reason) {
  // DOM "append an attribute".
  MutationObserver::queueAttributeRecord(*this, name, AtomicString::null());
  attributes_.push_back({name, value});
  didModifyAttribute(name, AtomicString::null(), value, reason);
}

void Element::removeAttributeInternal(size_t index, AttributeModification::Reason reason) {
  // DOM "remove an attribute".
  Attribute attr = attributes_[index];
  MutationObserver::queueAttributeRecord(*this, attr.name, attr.value);
  attributes_.erase(attributes_.begin() + static_cast<long>(index));
  if (rareData_) {
    auto& nodes = rareData_->attrNodes;
    for (auto it = nodes.begin(); it != nodes.end(); ++it)
      if ((*it)->qualifiedName() == attr.name) {
        (*it)->setOwnerElement(nullptr, attr.value);
        nodes.erase(it);
        break;
      }
  }
  didModifyAttribute(attr.name, attr.value, AtomicString::null(), reason);
}

void Element::slotNameAttributeChanged(const AtomicString& oldValue, const AtomicString& newValue, bool isSlotAttribute) {
  // DOM §4.2.2.1 attribute change steps for a slot's name and a slottable's
  // slot attribute: null and "" are the same name.
  if (oldValue == newValue || (newValue.isNull() && oldValue.isEmpty()) || (newValue.isEmpty() && oldValue.isNull())) return;
  if (isSlotAttribute) {
    if (Element* slot = assignedSlotInternal()) assignSlottables(*slot);
    assignSlot(*this);
  } else if (Node* root = getRootNode(); root->isShadowRoot()) {
    assignSlottablesForTree(*root);
  }
}

void Element::didModifyAttribute(const QualifiedName& name, const AtomicString& oldValue, const AtomicString& newValue,
                                 AttributeModification::Reason reason) {
  // DOM "handle attribute changes": the record was queued by the caller;
  // custom element reaction, then the attribute change steps.
  RefPtr<Element> protect(this);
  document().incrementTreeVersion();  // live collections filter on attributes
  if (customElementState() == kCustom)
    CustomElementReactionQueue::enqueueCallbackReaction(
        *this, "attributeChangedCallback",
        std::vector<CustomElementCallbackArg>{name.localName().string(), oldValue.string(), newValue.string(), name.namespaceURI().string()});
  if (name.namespaceURI().isNull()) {
    if (name.localName() == "style" && rareData_ && rareData_->inlineStyle && gInlineStyleHook) gInlineStyleHook(*this, newValue);
    if (name.localName() == attr_names::kId) {
      if (isConnected() || isInShadowTree()) {
        if (!oldValue.isEmpty()) treeScope().removeElementById(oldValue, *this);
        if (!newValue.isEmpty()) treeScope().addElementById(newValue, *this);
      }
      AtomicString oldId = id_;
      id_ = newValue;
      if (oldId != id_)
        if (RenderingHost* rendering = document().renderingHost()) rendering->idChanged(*this, oldId, id_);
    } else if (name.localName() == attr_names::kClass) {
      // The cached list is whatever was parsed last (or the new value, when nothing asked before the write): the old
      // classes come from the old attribute value.
      std::vector<AtomicString> oldClasses;
      splitClassTokens(oldValue, oldClasses);
      if (rareData_) rareData_->classNamesDirty = true;
      if (document().renderingHost()) document().renderingHost()->classAttributeChanged(*this, oldClasses, classNames());
    } else if (name.localName() == attr_names::kName) {
      if (isConnected() || isInShadowTree()) {
        if (!oldValue.isEmpty()) treeScope().removeElementByName(oldValue, *this);
        if (!newValue.isEmpty()) treeScope().addElementByName(newValue, *this);
      }
      if (isSlotElement()) slotNameAttributeChanged(oldValue, newValue, false);
    } else if (name.localName() == attr_names::kSlot) {
      slotNameAttributeChanged(oldValue, newValue, true);
    }
  }
  if (document().renderingHost()) document().renderingHost()->attributeChanged(*this, name);
  attributeChanged(AttributeModification{name, oldValue, newValue, reason});
  if (reason != AttributeModification::Reason::ByParser) setNeedsStyleRecalc(StyleChangeType::LocalChange);
}

void Element::attributeChanged(const AttributeModification&) {}

// --- DOM API ----------------------------------------------------------------------------------

void Element::setId(const AtomicString& id) { setAttribute(QualifiedName::attribute(attr_names::kId), id); }
String Element::className() const { return classAttribute().string(); }
void Element::setClassName(const String& v) { setAttribute(QualifiedName::attribute(attr_names::kClass), AtomicString(v)); }

DOMTokenList* Element::classList() {
  ElementRareData& rd = ensureRareData();
  if (!rd.classList) rd.classList = makeRef<DOMTokenList>(*this, QualifiedName::attribute(attr_names::kClass));
  return rd.classList.get();
}

DOMTokenList* Element::part() {
  ElementRareData& rd = ensureRareData();
  if (!rd.partList) rd.partList = makeRef<DOMTokenList>(*this, QualifiedName::attribute(attr_names::kPart));
  return rd.partList.get();
}

String Element::slot() const { return slotAttribute().string(); }
void Element::setSlot(const String& v) { setAttribute(QualifiedName::attribute(attr_names::kSlot), AtomicString(v)); }

bool Element::matches(const String& selectors, ExceptionState& es) {
  SelectorEngine* engine = document().selectorEngine();
  if (!engine) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "No selector engine.");
    return false;
  }
  RefPtr<SelectorEngine::Compiled> compiled = engine->compile(selectors, document(), es);
  if (!compiled) return false;
  return engine->matches(*compiled, *this, this);
}

Element* Element::closest(const String& selectors, ExceptionState& es) {
  // DOM §4.9 closest(): inclusive ancestors, scoping root this.
  SelectorEngine* engine = document().selectorEngine();
  if (!engine) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "No selector engine.");
    return nullptr;
  }
  RefPtr<SelectorEngine::Compiled> compiled = engine->compile(selectors, document(), es);
  if (!compiled) return nullptr;
  for (Element* e = this; e; e = e->parentElement())
    if (engine->matches(*compiled, *e, this)) return e;
  return nullptr;
}

Element* Element::previousElementSibling() const { return ElementTraversal::previousSibling(*this); }
Element* Element::nextElementSibling() const { return ElementTraversal::nextSibling(*this); }

namespace {
// DOM §4.9 "insert adjacent".
RefPtr<Node> insertAdjacent(Element& element, const String& where, RefPtr<Node> node, ExceptionState& es) {
  if (where.equalsIgnoringASCIICase(u"beforebegin")) {
    if (!element.parentNode()) return nullptr;
    return element.parentNode()->insertBefore(std::move(node), &element, es);
  }
  if (where.equalsIgnoringASCIICase(u"afterbegin")) return element.insertBefore(std::move(node), element.firstChild(), es);
  if (where.equalsIgnoringASCIICase(u"beforeend")) return element.insertBefore(std::move(node), nullptr, es);
  if (where.equalsIgnoringASCIICase(u"afterend")) {
    if (!element.parentNode()) return nullptr;
    return element.parentNode()->insertBefore(std::move(node), element.nextSibling(), es);
  }
  es.throwDOMException(DOMExceptionCode::SyntaxError,
                       "The value provided ('" + where + "') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.");
  return nullptr;
}
}  // namespace

Element* Element::insertAdjacentElement(const String& where, Element& element, ExceptionState& es) {
  RefPtr<Node> result = insertAdjacent(*this, where, &element, es);
  return result && !es.hadException() ? static_cast<Element*>(result.get()) : nullptr;
}

void Element::insertAdjacentText(const String& where, const String& data, ExceptionState& es) {
  insertAdjacent(*this, where, Text::create(document(), data), es);
}

// --- shadow DOM --------------------------------------------------------------------------------

bool Element::isValidShadowHost() const {
  // DOM §4.9 "valid shadow host name". Chrome 156 checks only the local name of the fixed list (an SVG-namespace
  // <div> may host a shadow root: behaviors.chrome.json "shadowHosts.svg"), but a valid custom element name needs the
  // HTML namespace (`createElementNS('urn:other', 'a-b').attachShadow()` throws NotSupportedError).
  static const char* const kNames[] = {"article", "aside", "blockquote", "body", "div", "footer", "h1", "h2", "h3", "h4", "h5", "h6",
                                       "header", "main", "nav", "p", "section", "span"};
  for (const char* n : kNames)
    if (localName() == n) return true;
  return isHTMLElement() && CustomElementRegistry::isValidCustomElementName(localName());
}

RefPtr<ShadowRoot> Element::attachShadow(const ShadowRootInit& init, ExceptionState& es) { return attachShadowRoot(init, false, es); }

ShadowRoot* Element::attachShadowRoot(const ShadowRootInit& init, bool declarative, ExceptionState& es) {
  // DOM §4.9 "attach a shadow root".
  if (!isValidShadowHost()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "This element does not support attachShadow");
    return nullptr;
  }
  if (CustomElementRegistry::isValidCustomElementName(localName()) || !isValue().isNull()) {
    CustomElementDefinition* def = lookupCustomElementDefinition(document(), namespaceURI(), localName(), isValue());
    if (def && def->disableShadow) {
      es.throwDOMException(DOMExceptionCode::NotSupportedError, "attachShadow() is disabled by disabledFeatures static field.");
      return nullptr;
    }
  }
  if (ShadowRoot* existing = authorShadowRoot()) {
    if (!existing->isDeclarative() || existing->mode() != init.mode) {
      es.throwDOMException(DOMExceptionCode::NotSupportedError, "Shadow root cannot be created on a host which already hosts a shadow tree.");
      return nullptr;
    }
    existing->removeAllChildren();
    existing->setIsDeclarative(false);
    return existing;
  }
  RefPtr<ShadowRoot> root = ShadowRoot::create(document(), *this, init, false);
  root->setIsDeclarative(declarative);
  root->setAvailableToElementInternals(customElementState() == kPrecustomized || customElementState() == kCustom);
  ensureRareData().shadowRoot = root;
  web::notifyWrapperOwnerChanged(*root);
  setNeedsStyleRecalc(StyleChangeType::Reattach);
  return root.get();
}

ShadowRoot* Element::shadowRoot() const {
  ShadowRoot* root = authorShadowRoot();
  return root && root->isOpen() ? root : nullptr;
}
ShadowRoot* Element::authorShadowRoot() const { return rareData_ ? rareData_->shadowRoot.get() : nullptr; }
ShadowRoot* Element::userAgentShadowRoot() const { return rareData_ ? rareData_->uaShadowRoot.get() : nullptr; }
ShadowRoot* Element::shadowRootForSlotting() const {
  if (!rareData_) return nullptr;
  return rareData_->shadowRoot ? rareData_->shadowRoot.get() : rareData_->uaShadowRoot.get();
}

ShadowRoot& Element::ensureUserAgentShadowRoot(SlotAssignmentMode mode) {
  ElementRareData& rd = ensureRareData();
  if (!rd.uaShadowRoot) {
    ShadowRootInit init{ShadowRootMode::Closed};
    init.slotAssignment = mode;
    rd.uaShadowRoot = ShadowRoot::create(document(), *this, init, true);
    web::notifyWrapperOwnerChanged(*rd.uaShadowRoot);
  }
  return *rd.uaShadowRoot;
}

// --- slots (DOM §4.2.2.1, HTML §4.12.4 HTMLSlotElement) ----------------------------------------

bool Element::isSlotElement() const { return tagName_.isHTML() && localName() == html_names::kSlot; }

const AtomicString& Element::slotName() const {
  const AtomicString& v = getAttribute(QualifiedName::attribute(attr_names::kName));
  return v.isNull() ? AtomicString::empty() : v;
}

const std::vector<Node*>& Element::assignedNodesInternal() const {
  static const std::vector<Node*> empty;
  return rareData_ ? rareData_->assignedNodes : empty;
}
void Element::setAssignedNodesInternal(std::vector<Node*> nodes) {
  if (!nodes.empty() || rareData_) ensureRareData().assignedNodes = std::move(nodes);
}
std::vector<Node*>& Element::assignedNodesForUpdate() { return ensureRareData().assignedNodes; }
const std::vector<Node*>& Element::manuallyAssignedNodes() const {
  static const std::vector<Node*> empty;
  return rareData_ ? rareData_->manualNodes : empty;
}

std::vector<Node*> Element::assignedNodes(bool flatten) const { return flatten ? findFlattenedSlottables(*this) : assignedNodesInternal(); }

std::vector<Element*> Element::assignedElements(bool flatten) const {
  std::vector<Element*> out;
  for (Node* n : assignedNodes(flatten))
    if (n->isElementNode()) out.push_back(static_cast<Element*>(n));
  return out;
}

void Element::assign(const std::vector<RefPtr<Node>>& nodes) {
  // HTML §4.12.4 HTMLSlotElement.assign().
  RefPtr<Element> protect(this);
  for (Node* n : std::vector<Node*>(manuallyAssignedNodes())) n->setManualSlotAssignment(nullptr);
  std::vector<Node*> set;
  // A node taken from a slot in another tree leaves that slot's assigned
  // nodes stale: recompute that tree too (Chrome's SetNeedsAssignmentRecalc
  // on the previous slot's shadow root).
  Node* root = getRootNode();
  std::vector<RefPtr<Node>> otherRoots;
  for (const RefPtr<Node>& n : nodes) {
    if (!n || !n->isSlottable()) continue;
    if (Element* previous = n->manualSlotAssignment(); previous && previous != this) {
      Node* previousRoot = previous->getRootNode();
      if (previousRoot != root && std::find(otherRoots.begin(), otherRoots.end(), previousRoot) == otherRoots.end())
        otherRoots.push_back(previousRoot);
    }
    n->setManualSlotAssignment(this);
    if (std::find(set.begin(), set.end(), n.get()) == set.end()) set.push_back(n.get());
  }
  ensureRareData().manualNodes = std::move(set);
  assignSlottablesForTree(*root);
  for (const RefPtr<Node>& other : otherRoots) assignSlottablesForTree(*other);
}

// --- custom elements -----------------------------------------------------------------------

CustomElementDefinition* Element::customElementDefinition() const { return rareData_ ? rareData_->definition.get() : nullptr; }
void Element::setCustomElementDefinition(CustomElementDefinition* def) {
  if (def || rareData_) ensureRareData().definition = def;
}
const AtomicString& Element::isValue() const { return rareData_ ? rareData_->isValue : AtomicString::null(); }
void Element::setIsValue(const AtomicString& v) {
  if (!v.isNull() || rareData_) ensureRareData().isValue = v;
}
bool Element::isDefined() const { return customElementState() == kUncustomized || customElementState() == kCustom; }

void Element::setCustomElementStateAndNotify(uint8_t state) {
  bool wasDefined = isDefined();
  setCustomElementState(state);
  if (wasDefined != isDefined())
    if (RenderingHost* rendering = document().renderingHost()) rendering->pseudoStateChanged(*this, PseudoState::Defined);
}

CustomElementReactionQueueData* Element::customElementReactions() const { return rareData_ ? &rareData_->reactions : nullptr; }
CustomElementReactionQueueData& Element::ensureCustomElementReactions() { return ensureRareData().reactions; }

RefPtr<ElementInternals> Element::attachInternals(ExceptionState& es) {
  // HTML §4.13.7.1 attachInternals().
  auto fail = [&](const char* message) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, message);
    return nullptr;
  };
  if (!isValue().isNull()) return fail("Unable to attach ElementInternals to a customized built-in element.");
  CustomElementDefinition* def = lookupCustomElementDefinition(document(), namespaceURI(), localName(), AtomicString::null());
  if (!def) return fail("Unable to attach ElementInternals to non-custom elements.");
  if (def->disableInternals) return fail("ElementInternals is disabled by disabledFeature static field.");
  if (elementInternals()) return fail("ElementInternals for the specified element was already attached.");
  if (customElementState() != kPrecustomized && customElementState() != kCustom)
    return fail("The attachInternals() function cannot be called prior to the execution of the custom element constructor.");
  ensureRareData().internals = makeRef<ElementInternals>(*this);
  return rareData_->internals;
}

ElementInternals* Element::elementInternals() const { return rareData_ ? rareData_->internals.get() : nullptr; }

bool Element::hasCustomState(const AtomicString& state) const {
  ElementInternals* internals = elementInternals();
  return internals && internals->states().setlikeHas(state.string());
}

// --- style data ------------------------------------------------------------------------------

bool PseudoKey::operator==(const PseudoKey& other) const {
  const PseudoKey* a = this;
  const PseudoKey* b = &other;
  while (a && b) {
    if (a->id != b->id || a->argument != b->argument) return false;
    a = a->parent;
    b = b->parent;
  }
  return a == b;  // both chains ended
}

namespace {
using PseudoChain = std::vector<std::pair<PseudoId, AtomicString>>;
PseudoChain canonicalPseudoChain(const PseudoKey& key) {
  PseudoChain chain;
  for (const PseudoKey* k = &key; k; k = k->parent) chain.emplace_back(k->id, k->argument);
  std::reverse(chain.begin(), chain.end());
  return chain;
}
template <typename Entries>
auto findPseudoEntry(Entries& entries, const PseudoKey& key) -> decltype(&entries[0]) {
  PseudoChain chain = canonicalPseudoChain(key);
  for (auto& e : entries)
    if (e.chain == chain) return &e;
  return nullptr;
}
}  // namespace

const std::shared_ptr<const style::ComputedStyle>& Element::pseudoElementStyle(const PseudoKey& key) const {
  static const std::shared_ptr<const style::ComputedStyle> none;
  if (!rareData_) return none;
  const auto* entry = findPseudoEntry(rareData_->pseudoEntries, key);
  return entry ? entry->style : none;
}

void Element::setPseudoElementStyle(const PseudoKey& key, std::shared_ptr<const style::ComputedStyle> style) {
  if (!style && !rareData_) return;
  auto& entries = ensureRareData().pseudoEntries;
  auto* entry = findPseudoEntry(entries, key);
  if (!entry) {
    if (!style) return;
    entries.push_back({canonicalPseudoChain(key), nullptr, nullptr});
    entry = &entries.back();
  }
  entry->style = std::move(style);
  if (!entry->style && !entry->layoutObject) entries.erase(entries.begin() + (entry - entries.data()));
}

layout::LayoutObject* Element::pseudoElementLayoutObject(const PseudoKey& key) const {
  if (!rareData_) return nullptr;
  const auto* entry = findPseudoEntry(rareData_->pseudoEntries, key);
  return entry ? entry->layoutObject : nullptr;
}

void Element::setPseudoElementLayoutObject(const PseudoKey& key, layout::LayoutObject* o) {
  if (!o && !rareData_) return;
  auto& entries = ensureRareData().pseudoEntries;
  auto* entry = findPseudoEntry(entries, key);
  if (!entry) {
    if (!o) return;
    entries.push_back({canonicalPseudoChain(key), nullptr, nullptr});
    entry = &entries.back();
  }
  entry->layoutObject = o;
  if (!entry->style && !entry->layoutObject) entries.erase(entries.begin() + (entry - entries.data()));
}

void Element::forEachPseudoElementData(
    const std::function<void(const PseudoKey&, const std::shared_ptr<const style::ComputedStyle>&, layout::LayoutObject*)>& fn) const {
  if (!rareData_ || !fn) return;
  // Copy: the callback may modify the map.
  auto entries = rareData_->pseudoEntries;
  for (const auto& e : entries) {
    std::vector<PseudoKey> keys(e.chain.size());
    for (size_t i = 0; i < e.chain.size(); ++i) {
      keys[i].id = e.chain[i].first;
      keys[i].argument = e.chain[i].second;
      keys[i].parent = i ? &keys[i - 1] : nullptr;
    }
    if (!keys.empty()) fn(keys.back(), e.style, e.layoutObject);
  }
}

void Element::clearPseudoElementData() {
  if (rareData_) rareData_->pseudoEntries.clear();
}
RefCountedBase* Element::animationData() const { return rareData_ ? rareData_->animationData.get() : nullptr; }
void Element::setAnimationData(RefPtr<RefCountedBase> data) { ensureRareData().animationData = std::move(data); }
void Element::setInlineStyleAttributeHook(InlineStyleAttributeHook hook) { gInlineStyleHook = hook; }

RefCountedBase* Element::inlineStyleData() const { return rareData_ ? rareData_->inlineStyle.get() : nullptr; }
void Element::setInlineStyleData(RefPtr<RefCountedBase> data) { ensureRareData().inlineStyle = std::move(data); }

AtomicString Element::computeInheritedLanguage() const {
  for (const Element* e = this; e; e = e->parentElement()) {
    const AtomicString& xmlLang = e->getAttributeNS(ns_names::kXML, AtomicString("lang"));
    if (!xmlLang.isNull()) return xmlLang;
    const AtomicString& lang = e->getAttribute(QualifiedName::attribute(attr_names::kLang));
    if (!lang.isNull()) return lang;
  }
  return AtomicString::null();
}

gfx::TextDirection Element::directionality() const {
  // HTML "the directionality": dir=ltr/rtl explicit, dir=auto handled by
  // html elements; inherit from parent otherwise.
  for (const Element* e = this; e; e = e->parentElement()) {
    const AtomicString& dir = e->getAttribute(QualifiedName::attribute(attr_names::kDir));
    if (dir.equalsIgnoringASCIICase(u"rtl")) return gfx::TextDirection::Rtl;
    if (dir.equalsIgnoringASCIICase(u"ltr")) return gfx::TextDirection::Ltr;
    if (dir.equalsIgnoringASCIICase(u"auto")) return e->directionalityForContent();
  }
  return gfx::TextDirection::Ltr;
}

gfx::TextDirection Element::directionalityForContent() const {
  // First strong character in the text content (simplified dir=auto).
  String text = textContent();
  for (size_t i = 0; i < text.length();) {
    uint32_t cp = decodeUtf16(text.view(), i);
    if ((cp >= 0x0590 && cp <= 0x08FF) || (cp >= 0xFB1D && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF)) return gfx::TextDirection::Rtl;
    if (isASCIIAlpha(cp) || (cp >= 0x00C0 && cp < 0x0590)) return gfx::TextDirection::Ltr;
  }
  return gfx::TextDirection::Ltr;
}

bool Element::isFocusable() const { return supportsFocus() && isConnected() && !isInert(); }

int Element::tabIndex() const {
  const AtomicString& v = getAttribute(QualifiedName::attribute(attr_names::kTabindex));
  if (!v.isNull())
    if (auto n = parseHTMLInteger(v.view())) return *n;
  return supportsFocus() ? 0 : -1;
}

namespace {
Element::InertHook gInertHook = nullptr;
}
void Element::setInertHook(InertHook hook) { gInertHook = hook; }

bool Element::isInert() const {
  for (const Element* e = this; e; e = e->parentElement())
    if (e->hasAttribute(QualifiedName::attribute(attr_names::kInert))) return true;
  return gInertHook && gInertHook(*this);
}

RefPtr<Node> Element::cloneNodeSelf(Document& document) const {
  // DOM "clone a single node" for an element: "create an element" (not
  // synchronous) with the is value, then append a copy of each attribute.
  RefPtr<Element> copy = document.createElement(tagName_, false, isValue());
  for (const Attribute& a : attributes_) copy->appendAttributeInternal(a.name, a.value, AttributeModification::Reason::ByCloning);
  return copy;
}

void Element::cloningSteps(Node& copy, bool) const {
  if (copy.isElementNode()) static_cast<Element&>(copy).cloneNonAttributePropertiesFrom(*this);
}

void Element::traceJS(JSTracer& tracer) const { ContainerNode::traceJS(tracer); }

// --- PresentationalHintCollector -----------------------------------------------------------

void PresentationalHintCollector::addDimension(const char* property, const AtomicString& attrValue) {
  auto dim = parseHTMLDimension(attrValue.view());
  if (!dim) return;
  add(property, String::number(dim->value) + (dim->isPercentage ? "%" : "px"));
}

void PresentationalHintCollector::addColor(const char* property, const AtomicString& attrValue) {
  // HTML "rules for parsing a legacy colour value" are in the html module;
  // pass through and let CSS parsing handle names/hex.
  String v = attrValue.string().stripWhitespace();
  if (v.isEmpty() || v.equalsIgnoringASCIICase(u"transparent")) return;
  if (!v.startsWith(u"#") && v.length() == 6) {
    bool hex = true;
    for (char16_t c : v.view()) hex &= isASCIIHexDigit(c);
    if (hex) v = "#" + v;
  }
  add(property, v);
}

}  // namespace web::dom
