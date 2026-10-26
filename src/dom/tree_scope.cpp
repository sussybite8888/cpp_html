#include "dom/tree_scope.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"

namespace web::dom {

Element* TreeScope::getElementById(const AtomicString& id) const {
  auto it = idMap_.find(id);
  if (it == idMap_.end() || it->second.empty()) return nullptr;
  return it->second.front();
}

const std::vector<Element*>* TreeScope::elementsById(const AtomicString& id) const {
  auto it = idMap_.find(id);
  return it == idMap_.end() ? nullptr : &it->second;
}

bool TreeScope::containsMultipleElementsWithId(const AtomicString& id) const {
  auto it = idMap_.find(id);
  return it != idMap_.end() && it->second.size() > 1;
}

void TreeScope::addElementById(const AtomicString& id, Element& element) {
  auto& list = idMap_[id];
  if (std::find(list.begin(), list.end(), &element) != list.end()) return;
  // Keep tree order so getElementById returns the first in the document.
  auto pos = std::find_if(list.begin(), list.end(), [&](Element* e) { return NodeTraversal::precedes(element, *e); });
  list.insert(pos, &element);
}

void TreeScope::removeElementById(const AtomicString& id, Element& element) {
  auto it = idMap_.find(id);
  if (it == idMap_.end()) return;
  it->second.erase(std::remove(it->second.begin(), it->second.end(), &element), it->second.end());
  if (it->second.empty()) idMap_.erase(it);
}

void TreeScope::addElementByName(const AtomicString& name, Element& element) {
  auto& list = nameMap_[name];
  if (std::find(list.begin(), list.end(), &element) == list.end()) list.push_back(&element);
}

void TreeScope::removeElementByName(const AtomicString& name, Element& element) {
  auto it = nameMap_.find(name);
  if (it == nameMap_.end()) return;
  it->second.erase(std::remove(it->second.begin(), it->second.end(), &element), it->second.end());
  if (it->second.empty()) nameMap_.erase(it);
}

const std::vector<Element*>* TreeScope::elementsByName(const AtomicString& name) const {
  auto it = nameMap_.find(name);
  return it == nameMap_.end() ? nullptr : &it->second;
}

Node* TreeScope::retarget(Node& a, const Node& b) const {
  // DOM §4.2.2.1: while A's root is a shadow root that is not a
  // shadow-including inclusive ancestor of B, set A to that root's host.
  Node* current = &a;
  while (true) {
    // Outside shadow trees the root is never a shadow root: skip treeRoot(),
    // which walks to the root of a detached tree.
    if (!current->isInShadowTree()) return current;
    Node* root = current->treeRoot();
    if (root->isShadowIncludingInclusiveAncestorOf(b)) return current;
    Element* host = static_cast<ShadowRoot*>(root)->hostElement();
    if (!host) return current;
    current = host;
  }
}

Element* TreeScope::activeElementForScope() const {
  // HTML §6.6.3 DocumentOrShadowRoot activeElement: the focused element
  // retargeted against this root; null when it is not in this tree.
  Document& doc = scopeDocument();
  Node* candidate = doc.focusedElement() && doc.focusedElement()->isConnected() ? doc.focusedElement() : static_cast<Node*>(&doc);
  candidate = retarget(*candidate, rootNode());
  if (candidate->getRootNode() != &rootNode()) return nullptr;
  if (!candidate->isDocumentNode()) return candidate->isElementNode() ? static_cast<Element*>(candidate) : nullptr;
  if (Element* body = doc.body()) return body;
  return doc.documentElement();
}

std::vector<TreeScope*> TreeScope::ancestorScopes() {
  std::vector<TreeScope*> out;
  for (TreeScope* s = this; s; s = s->parent_) out.push_back(s);
  return out;
}

}  // namespace web::dom
