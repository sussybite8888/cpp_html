// TreeScope: the id map and other per-tree indexes shared by Document and
// ShadowRoot (DOM §4.2.1 "document tree"/"shadow tree", HTML "tree scope"
// in Blink terms). Also provides retargeting (DOM §4.2.2.1) used by events
// and Selection.
#pragma once

#include <unordered_map>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"

namespace web::dom {

class ContainerNode;
class Document;
class Element;
class Node;
class ShadowRoot;

class TreeScope {
 public:
  virtual ~TreeScope() = default;
  ContainerNode& rootNode() const { return *rootNode_; }
  Document& scopeDocument() const { return *document_; }
  TreeScope* parentTreeScope() const { return parent_; }
  bool isDocumentScope() const { return parent_ == nullptr; }

  // Elements with this id in tree order; first is getElementById's answer.
  Element* getElementById(const AtomicString& id) const;
  const std::vector<Element*>* elementsById(const AtomicString& id) const;
  bool containsMultipleElementsWithId(const AtomicString& id) const;
  void addElementById(const AtomicString& id, Element& element);
  void removeElementById(const AtomicString& id, Element& element);
  // DOM "retarget" A against B (DOM §4.2.2.1).
  Node* retarget(Node& a, const Node& b) const;
  // DocumentOrShadowRoot.activeElement (HTML §6.6.3) for this scope.
  Element* activeElementForScope() const;
  // Elements with a `name` attribute (document.getElementsByName, form controls).
  void addElementByName(const AtomicString& name, Element& element);
  void removeElementByName(const AtomicString& name, Element& element);
  const std::vector<Element*>* elementsByName(const AtomicString& name) const;
  // Adopted stylesheets / style sheets list are owned by style:: (opaque).
  RefCountedBase* adoptedStyleSheetsData() const { return adoptedStyleSheets_.get(); }
  void setAdoptedStyleSheetsData(RefPtr<RefCountedBase> d) { adoptedStyleSheets_ = std::move(d); }
  // Ancestor tree scopes from this up to the document.
  std::vector<TreeScope*> ancestorScopes();

 protected:
  TreeScope(ContainerNode& root, Document& document, TreeScope* parent) : rootNode_(&root), document_(&document), parent_(parent) {}
  void setParentTreeScope(TreeScope* p) { parent_ = p; }
  void setScopeDocument(Document& d) { document_ = &d; }
  friend class Node;

 private:
  ContainerNode* rootNode_;
  Document* document_;
  TreeScope* parent_;
  std::unordered_map<AtomicString, std::vector<Element*>> idMap_;
  std::unordered_map<AtomicString, std::vector<Element*>> nameMap_;
  RefPtr<RefCountedBase> adoptedStyleSheets_;
};

}  // namespace web::dom
