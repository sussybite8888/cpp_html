// Attr (DOM §4.9.2) and NamedNodeMap (DOM §4.9.1). Attr nodes are created
// on demand and cached in ElementRareData; an Attr owned by an element reads
// through to the element's attribute vector.
#pragma once

#include <vector>

#include "dom/element.h"
#include "dom/node.h"

namespace web::dom {

class Attr final : public Node {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Attr> create(Document& document, const QualifiedName& name, const AtomicString& value);
  static RefPtr<Attr> createForElement(Element& element, const QualifiedName& name);
  const QualifiedName& qualifiedName() const { return name_; }
  const AtomicString& localName() const { return name_.localName(); }
  const AtomicString& namespaceURI() const { return name_.namespaceURI(); }
  const AtomicString& prefix() const { return name_.prefix(); }
  String name() const { return name_.toString(); }
  String nodeName() const override { return name(); }
  const AtomicString& value() const;
  void setValue(const AtomicString& value);
  String nodeValue() const override { return value().string(); }
  void setNodeValue(const String& v, ExceptionState&) override { setValue(AtomicString(v)); }
  String textContent() const override { return value().string(); }
  void setTextContent(const String& v, ExceptionState&) override { setValue(AtomicString(v)); }
  Element* ownerElement() const { return element_; }
  void setOwnerElement(Element* e, const AtomicString& detachedValue);
  bool specified() const { return true; }
  RefPtr<Node> cloneNodeSelf(Document& document) const override;
  const ScriptWrappable* wrapperOwner() const override;

 private:
  Attr(Document& document, const QualifiedName& name, const AtomicString& value, Element* element);
  QualifiedName name_;
  AtomicString standaloneValue_;  // used when not attached to an element
  Element* element_;
};

class NamedNodeMap final : public RefCounted<NamedNodeMap>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit NamedNodeMap(Element& element) : element_(&element) {}
  Element& element() const { return *element_; }
  unsigned length() const { return static_cast<unsigned>(element_->attributeCount()); }
  Attr* item(unsigned index);
  Attr* getNamedItem(const AtomicString& qualifiedName);
  Attr* getNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName);
  RefPtr<Attr> setNamedItem(Attr& attr, ExceptionState& es);
  RefPtr<Attr> setNamedItemNS(Attr& attr, ExceptionState& es) { return setNamedItem(attr, es); }
  RefPtr<Attr> removeNamedItem(const AtomicString& qualifiedName, ExceptionState& es);
  RefPtr<Attr> removeNamedItemNS(const AtomicString& namespaceURI, const AtomicString& localName, ExceptionState& es);
  std::vector<String> supportedPropertyNames() const;
  const ScriptWrappable* wrapperOwner() const override;

 private:
  Element* element_;
};

}  // namespace web::dom
