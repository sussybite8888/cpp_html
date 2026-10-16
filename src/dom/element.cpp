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
Element::~Element() = default;

ElementRareData& Element::ensureRareData() {
  if (!rareData_) rareData_ = std::make_unique<ElementRareData>();
  return *rareData_;
}

String Element::tagName() const {
  if (tagName_.isHTML() && document().isHTMLDocument()) return tagName_.toString().toUpperASCII();
  return tagName_.toString();
}

// --- attributes -------------------------------------------------------------------------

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

const Attribute* Element::findAttributeByQualifiedName(const AtomicString& qualifiedName) const {
  // DOM "get an attribute by name": lowercase for HTML elements in HTML docs.
  AtomicString name = (isHTMLElement() && document().isHTMLDocument()) ? qualifiedName.toLowerASCII() : qualifiedName;
  for (const Attribute& a : attributes_)
    if (a.name.toString() == name.string()) return &a;
  return nullptr;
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
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  for (const Attribute& a : attributes_)
    if (a.name.localName() == localName && a.name.namespaceURI() == ns) return a.value;
  return AtomicString::null();
}

const AtomicString& Element::classAttribute() const { return getAttribute(QualifiedName::attribute(attr_names::kClass)); }
const AtomicString& Element::slotAttribute() const { return getAttribute(QualifiedName::attribute(attr_names::kSlot)); }
bool Element::hasClass() const { return !classAttribute().isEmpty(); }

const std::vector<AtomicString>& Element::classNames() const {
  static const std::vector<AtomicString> empty;
  if (!rareData_ || rareData_->classNamesDirty) {
    const AtomicString& cls = classAttribute();
    if (cls.isEmpty() && !rareData_) return empty;
    ElementRareData& rd = const_cast<Element*>(this)->ensureRareData();
    rd.classNames.clear();
    for (const String& s : cls.string().splitOnWhitespace()) {
      AtomicString token(s);
      if (std::find(rd.classNames.begin(), rd.classNames.end(), token) == rd.classNames.end()) rd.classNames.push_back(token);
    }
    rd.classNamesDirty = false;
  }
  return rareData_->classNames;
}

void Element::setAttribute(const QualifiedName& name, const AtomicString& value) {
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].matches(name)) {
      setAttributeInternal(i, value, AttributeModification::Reason::Directly);
      return;
    }
  appendAttributeInternal(name, value, AttributeModification::Reason::Directly);
}

namespace {
bool isValidAttributeName(const AtomicString& name) {
  // XML Name production (simplified: first char letter/underscore/colon, rest
  // name chars). Matches "validate" from DOM §1.5 closely enough for HTML.
  if (name.isEmpty()) return false;
  for (size_t i = 0; i < name.length(); ++i) {
    char16_t c = name[i];
    bool ok = isASCIIAlpha(c) || c == '_' || c == ':' || c >= 0x80 || (i > 0 && (isASCIIDigit(c) || c == '-' || c == '.'));
    if (!ok) return false;
  }
  return true;
}
}  // namespace

void Element::setAttribute(const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es) {
  if (!isValidAttributeName(qualifiedName)) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "'" + qualifiedName.string() + "' is not a valid attribute name.");
    return;
  }
  AtomicString name = (isHTMLElement() && document().isHTMLDocument()) ? qualifiedName.toLowerASCII() : qualifiedName;
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].name.toString() == name.string()) {
      setAttributeInternal(i, value, AttributeModification::Reason::Directly);
      return;
    }
  appendAttributeInternal(QualifiedName::attribute(name), value, AttributeModification::Reason::Directly);
}

void Element::setAttributeNS(const AtomicString& namespaceURI, const AtomicString& qualifiedName, const AtomicString& value, ExceptionState& es) {
  // DOM "validate and extract".
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  AtomicString prefix, localName = qualifiedName;
  size_t colon = qualifiedName.string().find(u':');
  if (colon != StringView::npos) {
    prefix = AtomicString(qualifiedName.string().substring(0, colon));
    localName = AtomicString(qualifiedName.string().substring(colon + 1));
  }
  if (!isValidAttributeName(localName) || (!prefix.isNull() && !isValidAttributeName(prefix))) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "Invalid qualified name.");
    return;
  }
  if ((!prefix.isNull() && ns.isNull()) || (prefix == "xml" && ns != ns_names::kXML) ||
      ((qualifiedName == "xmlns" || prefix == "xmlns") != (ns == ns_names::kXMLNS))) {
    es.throwDOMException(DOMExceptionCode::NamespaceError, "Namespace mismatch.");
    return;
  }
  QualifiedName q(prefix, localName, ns);
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].matches(q)) {
      attributes_[i].name = q;  // prefix may change
      setAttributeInternal(i, value, AttributeModification::Reason::Directly);
      return;
    }
  appendAttributeInternal(q, value, AttributeModification::Reason::Directly);
}

void Element::removeAttribute(const QualifiedName& name) {
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].matches(name)) {
      removeAttributeInternal(i, AttributeModification::Reason::Directly);
      return;
    }
}

void Element::removeAttribute(const AtomicString& qualifiedName) {
  AtomicString name = (isHTMLElement() && document().isHTMLDocument()) ? qualifiedName.toLowerASCII() : qualifiedName;
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].name.toString() == name.string()) {
      removeAttributeInternal(i, AttributeModification::Reason::Directly);
      return;
    }
}

void Element::removeAttributeNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  for (size_t i = 0; i < attributes_.size(); ++i)
    if (attributes_[i].name.localName() == localName && attributes_[i].name.namespaceURI() == ns) {
      removeAttributeInternal(i, AttributeModification::Reason::Directly);
      return;
    }
}

bool Element::toggleAttribute(const AtomicString& qualifiedName, std::optional<bool> force, ExceptionState& es) {
  if (!isValidAttributeName(qualifiedName)) {
    es.throwDOMException(DOMExceptionCode::InvalidCharacterError, "Invalid attribute name.");
    return false;
  }
  bool has = hasAttribute(qualifiedName);
  if (!has) {
    if (!force.has_value() || *force) {
      setAttribute(qualifiedName, AtomicString::empty(), es);
      return true;
    }
    return false;
  }
  if (!force.has_value() || !*force) {
    removeAttribute(qualifiedName);
    return false;
  }
  return true;
}

std::vector<String> Element::getAttributeNames() const {
  std::vector<String> out;
  for (const Attribute& a : attributes_) out.push_back(a.name.toString());
  return out;
}

Attr* Element::getAttributeNode(const AtomicString& qualifiedName) {
  const Attribute* a = findAttributeByQualifiedName(qualifiedName);
  if (!a) return nullptr;
  ElementRareData& rd = ensureRareData();
  for (auto& attr : rd.attrNodes)
    if (attr->qualifiedName() == a->name) return attr.get();
  rd.attrNodes.push_back(Attr::createForElement(*this, a->name));
  return rd.attrNodes.back().get();
}

Attr* Element::getAttributeNodeNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  for (const Attribute& a : attributes_)
    if (a.name.localName() == localName && a.name.namespaceURI() == ns) return getAttributeNode(AtomicString(a.name.toString()));
  return nullptr;
}

RefPtr<Attr> Element::setAttributeNode(Attr& attr, ExceptionState& es) {
  if (attr.ownerElement() && attr.ownerElement() != this) {
    es.throwDOMException(DOMExceptionCode::InUseAttributeError, "The attribute is in use.");
    return nullptr;
  }
  RefPtr<Attr> old;
  if (Attr* existing = getAttributeNodeNS(attr.namespaceURI(), attr.localName())) {
    if (existing == &attr) return &attr;
    old = existing;
    AtomicString detachedValue = old->value();
    old->setOwnerElement(nullptr, detachedValue);
    ElementRareData& rd = ensureRareData();
    rd.attrNodes.erase(std::remove(rd.attrNodes.begin(), rd.attrNodes.end(), old), rd.attrNodes.end());
  }
  AtomicString value = attr.value();
  setAttribute(attr.qualifiedName(), value);
  attr.setOwnerElement(this, value);
  ensureRareData().attrNodes.push_back(&attr);
  return old;
}

RefPtr<Attr> Element::removeAttributeNode(Attr& attr, ExceptionState& es) {
  if (attr.ownerElement() != this) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The attribute is not owned by this element.");
    return nullptr;
  }
  RefPtr<Attr> keep(&attr);
  AtomicString value = attr.value();
  removeAttribute(attr.qualifiedName());
  attr.setOwnerElement(nullptr, value);
  if (rareData_) rareData_->attrNodes.erase(std::remove(rareData_->attrNodes.begin(), rareData_->attrNodes.end(), keep), rareData_->attrNodes.end());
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
  attributes_ = std::move(attributes);
  for (const Attribute& a : attributes_) {
    if (a.name.localName() == attr_names::kId && a.name.namespaceURI().isNull()) id_ = a.value;
    attributeChanged(AttributeModification{a.name, AtomicString::null(), a.value, AttributeModification::Reason::ByParser});
  }
}

void Element::setAttributeInternal(size_t index, const AtomicString& value, AttributeModification::Reason reason) {
  Attribute& attr = attributes_[index];
  AtomicString oldValue = attr.value;
  QualifiedName name = attr.name;
  MutationObserver::queueAttributeRecord(*this, name, oldValue);
  attr.value = value;
  didModifyAttribute(name, oldValue, value, reason);
}

void Element::appendAttributeInternal(const QualifiedName& name, const AtomicString& value, AttributeModification::Reason reason) {
  MutationObserver::queueAttributeRecord(*this, name, AtomicString::null());
  attributes_.push_back({name, value});
  didModifyAttribute(name, AtomicString::null(), value, reason);
}

void Element::removeAttributeInternal(size_t index, AttributeModification::Reason reason) {
  Attribute attr = attributes_[index];
  MutationObserver::queueAttributeRecord(*this, attr.name, attr.value);
  attributes_.erase(attributes_.begin() + static_cast<long>(index));
  if (rareData_)
    for (auto& node : rareData_->attrNodes)
      if (node->qualifiedName() == attr.name) node->setOwnerElement(nullptr, attr.value);
  didModifyAttribute(attr.name, attr.value, AtomicString::null(), reason);
}

void Element::didModifyAttribute(const QualifiedName& name, const AtomicString& oldValue, const AtomicString& newValue,
                                 AttributeModification::Reason reason) {
  if (name.namespaceURI().isNull()) {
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
      std::vector<AtomicString> oldClasses = classNames();
      if (rareData_) rareData_->classNamesDirty = true;
      if (document().renderingHost()) document().renderingHost()->classAttributeChanged(*this, oldClasses, classNames());
    } else if (name.localName() == attr_names::kName) {
      if (isConnected()) {
        if (!oldValue.isEmpty()) treeScope().removeElementByName(oldValue, *this);
        if (!newValue.isEmpty()) treeScope().addElementByName(newValue, *this);
      }
    } else if (name.localName() == attr_names::kSlot) {
      if (ShadowRoot* root = parentNode() && parentNode()->isElementNode() ? static_cast<Element*>(parentNode())->authorShadowRoot() : nullptr)
        root->setSlotAssignmentDirty();
    }
  }
  if (document().renderingHost()) document().renderingHost()->attributeChanged(*this, name);
  attributeChanged(AttributeModification{name, oldValue, newValue, reason});
  // Custom element attributeChangedCallback.
  if (CustomElementDefinition* def = customElementDefinition(); def && customElementState() == kCustom && def->observesAttribute(name.localName()))
    CustomElementReactionQueue::enqueueCallbackReaction(*this, "attributeChangedCallback",
                                                        {name.localName().string(), oldValue.string(), newValue.string(), name.namespaceURI().string()});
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

Element* Element::insertAdjacentElement(const String& where, Element& element, ExceptionState& es) {
  String w = where.toLowerASCII();
  RefPtr<Node> result;
  if (w == "beforebegin") {
    if (!parentNode()) return nullptr;
    result = parentNode()->insertBefore(&element, this, es);
  } else if (w == "afterbegin") {
    result = insertBefore(&element, firstChild(), es);
  } else if (w == "beforeend") {
    result = appendChild(&element, es);
  } else if (w == "afterend") {
    if (!parentNode()) return nullptr;
    result = parentNode()->insertBefore(&element, nextSibling(), es);
  } else {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + where + "') is not one of 'beforeBegin', 'afterBegin', 'beforeEnd', or 'afterEnd'.");
    return nullptr;
  }
  return result ? static_cast<Element*>(result.get()) : nullptr;
}

void Element::insertAdjacentText(const String& where, const String& data, ExceptionState& es) {
  RefPtr<Text> text = Text::create(document(), data);
  String w = where.toLowerASCII();
  if (w == "beforebegin") {
    if (parentNode()) parentNode()->insertBefore(text, this, es);
  } else if (w == "afterbegin") {
    insertBefore(text, firstChild(), es);
  } else if (w == "beforeend") {
    appendChild(text, es);
  } else if (w == "afterend") {
    if (parentNode()) parentNode()->insertBefore(text, nextSibling(), es);
  } else {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "Invalid position.");
  }
}

// --- shadow DOM --------------------------------------------------------------------------------

bool Element::isValidShadowHost() const {
  if (!isHTMLElement()) return false;
  static const char* const kNames[] = {"article", "aside", "blockquote", "body", "div", "footer", "h1", "h2", "h3", "h4", "h5", "h6",
                                       "header", "main", "nav", "p", "section", "span"};
  for (const char* n : kNames)
    if (localName() == n) return true;
  return CustomElementRegistry::isValidCustomElementName(localName());
}

RefPtr<ShadowRoot> Element::attachShadow(const ShadowRootInit& init, ExceptionState& es) {
  if (!isValidShadowHost()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "This element does not support attachShadow");
    return nullptr;
  }
  if (CustomElementDefinition* def = customElementDefinition(); def && def->disableShadow) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "attachShadow() is disabled by disabledFeatures static field.");
    return nullptr;
  }
  if (ShadowRoot* existing = authorShadowRoot()) {
    if (existing->isDeclarative() && existing->mode() == init.mode) {
      existing->removeAllChildren();
      existing->setIsDeclarative(false);
      return existing;
    }
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "Shadow root cannot be created on a host which already hosts a shadow tree.");
    return nullptr;
  }
  RefPtr<ShadowRoot> root = ShadowRoot::create(document(), *this, init, false);
  ensureRareData().shadowRoot = root;
  root->setTreeScopeRecursively(*root, isConnected(), true);
  setNeedsStyleRecalc(StyleChangeType::Reattach);
  return root;
}

ShadowRoot* Element::shadowRoot() const {
  ShadowRoot* root = authorShadowRoot();
  return root && root->isOpen() ? root : nullptr;
}
ShadowRoot* Element::authorShadowRoot() const { return rareData_ ? rareData_->shadowRoot.get() : nullptr; }
ShadowRoot* Element::userAgentShadowRoot() const { return rareData_ ? rareData_->uaShadowRoot.get() : nullptr; }

ShadowRoot& Element::ensureUserAgentShadowRoot() {
  ElementRareData& rd = ensureRareData();
  if (!rd.uaShadowRoot) {
    rd.uaShadowRoot = ShadowRoot::create(document(), *this, ShadowRootInit{ShadowRootMode::Closed}, true);
    rd.uaShadowRoot->setTreeScopeRecursively(*rd.uaShadowRoot, isConnected(), true);
  }
  return *rd.uaShadowRoot;
}

// --- custom elements -----------------------------------------------------------------------

CustomElementDefinition* Element::customElementDefinition() const { return rareData_ ? rareData_->definition.get() : nullptr; }
void Element::setCustomElementDefinition(CustomElementDefinition* def) { ensureRareData().definition = def; }
const AtomicString& Element::isValue() const { return rareData_ ? rareData_->isValue : AtomicString::null(); }
void Element::setIsValue(const AtomicString& v) { ensureRareData().isValue = v; }
bool Element::isDefined() const { return customElementState() == kUncustomized || customElementState() == kCustom; }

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

bool Element::isInert() const {
  for (const Element* e = this; e; e = e->parentElement())
    if (e->hasAttribute(QualifiedName::attribute(attr_names::kInert))) return true;
  return false;
}

RefPtr<Node> Element::cloneNodeSelf(Document& document) const {
  RefPtr<Element> copy = document.createElement(tagName_, false, isValue());
  std::vector<Attribute> attrs = attributes_;
  copy->parserSetAttributes(std::move(attrs));
  copy->cloneNonAttributePropertiesFrom(*this);
  return copy;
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
