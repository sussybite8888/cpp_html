// NodeList, HTMLCollection, DOMTokenList, DOMStringMap (DOM §4.2.10, §7).
//
// Live collections cache their item vector and invalidate it when the
// document tree version (or, for class/name/id filters, the attribute
// version) changes. The cache is keyed by Document::domTreeVersion(), which
// every mutation bumps, so a stale cache is impossible and lookups in a
// quiescent tree are O(1) after the first fill.
#pragma once

#include <functional>
#include <vector>

#include "dom/element.h"
#include "dom/node.h"

namespace web::dom {

class NodeList : public RefCounted<NodeList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~NodeList() override = default;
  virtual unsigned length() const = 0;
  virtual Node* item(unsigned index) const = 0;
  virtual bool isLive() const { return false; }
  virtual bool isChildNodeList() const { return false; }
};

// Snapshot (querySelectorAll, getElementsByName of removed nodes...).
class StaticNodeList final : public NodeList {
  DEFINE_WRAPPERTYPEINFO_AS(NodeList);

 public:
  static RefPtr<StaticNodeList> create(std::vector<RefPtr<Node>> nodes) { return adoptRef(new StaticNodeList(std::move(nodes))); }
  unsigned length() const override { return static_cast<unsigned>(nodes_.size()); }
  Node* item(unsigned index) const override { return index < nodes_.size() ? nodes_[index].get() : nullptr; }
  const std::vector<RefPtr<Node>>& nodes() const { return nodes_; }

 private:
  explicit StaticNodeList(std::vector<RefPtr<Node>> nodes) : nodes_(std::move(nodes)) {}
  std::vector<RefPtr<Node>> nodes_;
};

// node.childNodes
class ChildNodeList final : public NodeList {
  DEFINE_WRAPPERTYPEINFO_AS(NodeList);

 public:
  explicit ChildNodeList(ContainerNode& owner) : owner_(&owner) {}
  unsigned length() const override;
  Node* item(unsigned index) const override;
  bool isLive() const override { return true; }
  bool isChildNodeList() const override { return true; }
  const ScriptWrappable* wrapperOwner() const override;

 private:
  ContainerNode* owner_;
  mutable uint64_t cachedVersion_ = ~0ull;
  mutable std::vector<Node*> cache_;
};

enum class CollectionType : uint8_t {
  Children, TagName, TagNameNS, ClassName, Name, DocumentImages, DocumentEmbeds, DocumentLinks, DocumentForms,
  DocumentScripts, DocumentAnchors, DocumentApplets, DocumentAll, FormControls, SelectOptions, TableRows,
  TableSections, TableCells, TBodies, DataListOptions, SelectedOptions, LabelsFor, Custom
};

class HTMLCollection : public RefCounted<HTMLCollection>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using Filter = std::function<bool(const Element&)>;
  HTMLCollection(ContainerNode& root, CollectionType type, Filter filter, bool subtree = true);
  ~HTMLCollection() override = default;
  unsigned length() const;
  Element* item(unsigned index) const;
  // DOM: first element with matching id, else first with matching name (HTML elements).
  Element* namedItem(const AtomicString& name) const;
  std::vector<String> supportedPropertyNames() const;
  ContainerNode& rootNode() const { return *root_; }
  CollectionType type() const { return type_; }
  const std::vector<Element*>& elements() const;  // cached vector
  const ScriptWrappable* wrapperOwner() const override;

 protected:
  void invalidateCacheIfNeeded() const;
  ContainerNode* root_;
  CollectionType type_;
  Filter filter_;
  bool subtree_;
  mutable uint64_t cachedVersion_ = ~0ull;
  mutable std::vector<Element*> cache_;
};

// classList, relList, part, sandbox, htmlFor... backed by an attribute.
class DOMTokenList final : public RefCounted<DOMTokenList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  DOMTokenList(Element& element, const QualifiedName& attribute, std::function<bool(const String&)> supportedTokens = nullptr);
  unsigned length() const;
  String item(unsigned index) const;
  bool contains(const String& token) const;
  void add(const std::vector<String>& tokens, ExceptionState& es);
  void remove(const std::vector<String>& tokens, ExceptionState& es);
  bool toggle(const String& token, std::optional<bool> force, ExceptionState& es);
  bool replace(const String& token, const String& newToken, ExceptionState& es);
  bool supports(const String& token, ExceptionState& es) const;
  String value() const;
  void setValue(const String& v);
  std::vector<String> tokens() const;  // ordered set
  const ScriptWrappable* wrapperOwner() const override;

 private:
  bool validateToken(const String& token, ExceptionState& es) const;
  void updateAttribute(const std::vector<String>& tokens);
  Element* element_;
  QualifiedName attribute_;
  std::function<bool(const String&)> supported_;
};

// element.dataset: data-* attributes as properties.
class DOMStringMap final : public RefCounted<DOMStringMap>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit DOMStringMap(Element& element) : element_(&element) {}
  std::vector<String> names() const;  // camelCased property names
  String get(const String& name, bool& found) const;
  void set(const String& name, const String& value, ExceptionState& es);
  bool remove(const String& name);
  static String toAttributeName(const String& property, ExceptionState& es);  // "fooBar" -> "data-foo-bar"
  static String toPropertyName(const String& attribute);                      // "data-foo-bar" -> "fooBar"
  const ScriptWrappable* wrapperOwner() const override;

 private:
  Element* element_;
};

}  // namespace web::dom
