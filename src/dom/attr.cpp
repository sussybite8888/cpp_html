// Attr and NamedNodeMap (DOM §4.9.1, §4.9.2).
// Owner: dom-core-shadow-custom (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include <algorithm>
#include "base/string_utils.h"
#include "dom/abort_controller.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

// --- Attr / NamedNodeMap ---------------------------------------------------------------------------

Attr::Attr(Document& document, const QualifiedName& name, const AtomicString& value, Element* element)
    : Node(document, NodeType::Attribute), name_(name), standaloneValue_(value), element_(element) {}

RefPtr<Attr> Attr::create(Document& document, const QualifiedName& name, const AtomicString& value) {
  return adoptRef(new Attr(document, name, value, nullptr));
}
RefPtr<Attr> Attr::createForElement(Element& element, const QualifiedName& name) {
  return adoptRef(new Attr(element.document(), name, AtomicString::null(), &element));
}
const AtomicString& Attr::value() const { return element_ ? element_->getAttribute(name_) : standaloneValue_; }
void Attr::setValue(const AtomicString& value) {
  if (element_)
    element_->setAttribute(name_, value);
  else
    standaloneValue_ = value;
}
void Attr::setOwnerElement(Element* e, const AtomicString& detachedValue) {
  if (!e) standaloneValue_ = detachedValue;
  element_ = e;
}
RefPtr<Node> Attr::cloneNodeSelf(Document& document) const { return Attr::create(document, name_, value()); }
const ScriptWrappable* Attr::wrapperOwner() const { return element_; }

Attr* NamedNodeMap::item(unsigned index) {
  if (index >= element_->attributeCount()) return nullptr;
  return element_->getAttributeNode(AtomicString(element_->attributeAt(index).name.toString()));
}
Attr* NamedNodeMap::getNamedItem(const AtomicString& qualifiedName) { return element_->getAttributeNode(qualifiedName); }
Attr* NamedNodeMap::getNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName) {
  return element_->getAttributeNodeNS(namespaceURI, localName);
}
RefPtr<Attr> NamedNodeMap::setNamedItem(Attr& attr, ExceptionState& es) { return element_->setAttributeNode(attr, es); }
RefPtr<Attr> NamedNodeMap::removeNamedItem(const AtomicString& qualifiedName, ExceptionState& es) {
  Attr* attr = element_->getAttributeNode(qualifiedName);
  if (!attr) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "No item with name '" + qualifiedName.string() + "' was found.");
    return nullptr;
  }
  return element_->removeAttributeNode(*attr, es);
}
RefPtr<Attr> NamedNodeMap::removeNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName, ExceptionState& es) {
  Attr* attr = element_->getAttributeNodeNS(namespaceURI, localName);
  if (!attr) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "No item with name '" + localName.string() + "' was found.");
    return nullptr;
  }
  return element_->removeAttributeNode(*attr, es);
}
std::vector<String> NamedNodeMap::supportedPropertyNames() const { return element_->getAttributeNames(); }
const ScriptWrappable* NamedNodeMap::wrapperOwner() const { return element_; }

}  // namespace web::dom
