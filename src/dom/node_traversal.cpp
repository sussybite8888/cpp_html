#include "dom/node_traversal.h"

#include <algorithm>

#include "dom/shadow_root.h"

namespace web::dom {

namespace NodeTraversal {

Node* next(const Node& node, const Node* stayWithin) {
  if (node.firstChild()) return node.firstChild();
  return nextSkippingChildren(node, stayWithin);
}

Node* nextSkippingChildren(const Node& node, const Node* stayWithin) {
  if (&node == stayWithin) return nullptr;
  if (node.nextSibling()) return node.nextSibling();
  for (const Node* p = node.parentNode(); p && p != stayWithin; p = p->parentNode())
    if (p->nextSibling()) return p->nextSibling();
  return nullptr;
}

Node* previous(const Node& node, const Node* stayWithin) {
  if (&node == stayWithin) return nullptr;
  if (Node* prev = node.previousSibling()) return lastWithin(*prev) ? lastWithin(*prev) : prev;
  return node.parentNode();
}

Node* lastWithin(const Node& node) {
  Node* last = node.lastChild();
  while (last && last->lastChild()) last = last->lastChild();
  return last;
}

Node* nextPostOrder(const Node& node, const Node* stayWithin) {
  if (&node == stayWithin) return nullptr;
  if (!node.nextSibling()) return node.parentNode();
  Node* n = node.nextSibling();
  while (n->firstChild()) n = n->firstChild();
  return n;
}

Node* previousPostOrder(const Node& node, const Node* stayWithin) {
  if (node.lastChild()) return node.lastChild();
  if (&node == stayWithin) return nullptr;
  if (node.previousSibling()) return node.previousSibling();
  for (const Node* p = node.parentNode(); p && p != stayWithin; p = p->parentNode())
    if (p->previousSibling()) return p->previousSibling();
  return nullptr;
}

Node* childAt(const ContainerNode& parent, unsigned index) {
  Node* c = parent.firstChild();
  while (c && index--) c = c->nextSibling();
  return c;
}

unsigned index(const Node& node) {
  unsigned i = 0;
  for (Node* n = node.previousSibling(); n; n = n->previousSibling()) ++i;
  return i;
}

Node* commonAncestor(const Node& a, const Node& b) {
  for (const Node* x = &a; x; x = x->parentNode())
    if (x->contains(&b)) return const_cast<Node*>(x);
  return nullptr;
}

bool precedes(const Node& a, const Node& b) {
  if (&a == &b) return false;
  // Walk up to a common ancestor, compare child indices.
  std::vector<const Node*> pa, pb;
  for (const Node* n = &a; n; n = n->parentNode()) pa.push_back(n);
  for (const Node* n = &b; n; n = n->parentNode()) pb.push_back(n);
  size_t ia = pa.size(), ib = pb.size();
  while (ia > 0 && ib > 0 && pa[ia - 1] == pb[ib - 1]) {
    --ia;
    --ib;
  }
  if (ia == 0) return true;   // a is an ancestor of b
  if (ib == 0) return false;  // b is an ancestor of a
  const Node* ca = pa[ia - 1];
  const Node* cb = pb[ib - 1];
  for (const Node* s = ca; s; s = s->nextSibling())
    if (s == cb) return true;
  return false;
}

}  // namespace NodeTraversal

namespace ElementTraversal {

Element* firstChild(const Node& parent) {
  for (Node* n = parent.firstChild(); n; n = n->nextSibling())
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}
Element* lastChild(const Node& parent) {
  for (Node* n = parent.lastChild(); n; n = n->previousSibling())
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}
Element* nextSibling(const Node& node) {
  for (Node* n = node.nextSibling(); n; n = n->nextSibling())
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}
Element* previousSibling(const Node& node) {
  for (Node* n = node.previousSibling(); n; n = n->previousSibling())
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}
Element* next(const Node& node, const Node* stayWithin) {
  for (Node* n = NodeTraversal::next(node, stayWithin); n; n = NodeTraversal::next(*n, stayWithin))
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}
Element* nextSkippingChildren(const Node& node, const Node* stayWithin) {
  for (Node* n = NodeTraversal::nextSkippingChildren(node, stayWithin); n; n = NodeTraversal::next(*n, stayWithin))
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}
Element* previous(const Node& node, const Node* stayWithin) {
  for (Node* n = NodeTraversal::previous(node, stayWithin); n; n = NodeTraversal::previous(*n, stayWithin))
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}
Element* firstWithin(const Node& root) { return next(root, &root); }
Element* lastWithin(const Node& root) {
  for (Node* n = NodeTraversal::lastWithin(root); n && n != &root; n = NodeTraversal::previous(*n, &root))
    if (n->isElementNode()) return static_cast<Element*>(n);
  return nullptr;
}

}  // namespace ElementTraversal

namespace FlatTreeTraversal {

// CSS Scoping §3.1 flat tree: a host's flat children are its shadow root's
// children; a slot in a shadow tree with assigned nodes has those as flat
// children (else its own children, the fallback content); light children of
// a host are in the flat tree only through their assigned slot. Slot
// assignment is eager (shadow_root.cpp), so every step reads current state.
namespace {
ShadowRoot* shadowRootOf(const Node& node) {
  return node.isElementNode() ? static_cast<const Element&>(node).shadowRootForSlotting() : nullptr;
}
const Element* slotWithAssignedNodes(const Node& node) {
  if (!node.isElementNode() || !node.isInShadowTree()) return nullptr;
  auto& e = static_cast<const Element&>(node);
  return e.isSlotElement() && !e.assignedNodesInternal().empty() ? &e : nullptr;
}
}  // namespace

ContainerNode* parent(const Node& node) {
  if (node.isShadowRoot()) return static_cast<const ShadowRoot&>(node).hostElement();
  ContainerNode* p = node.parentNode();
  if (!p) return nullptr;
  if (shadowRootOf(*p)) return node.assignedSlotInternal();  // unassigned light children are not in the flat tree
  if (p->isShadowRoot()) return static_cast<ShadowRoot*>(p)->hostElement();
  if (slotWithAssignedNodes(*p)) return nullptr;  // fallback content of a slot with assigned nodes
  return p;
}

std::vector<Node*> children(const Node& node) {
  std::vector<Node*> out;
  for (Node* c = firstChild(node); c; c = nextSibling(*c)) out.push_back(c);
  return out;
}

Node* firstChild(const Node& node) {
  if (ShadowRoot* root = shadowRootOf(node)) return root->firstChild();
  if (const Element* slot = slotWithAssignedNodes(node)) return slot->assignedNodesInternal().front();
  return node.firstChild();
}
Node* lastChild(const Node& node) {
  if (ShadowRoot* root = shadowRootOf(node)) return root->lastChild();
  if (const Element* slot = slotWithAssignedNodes(node)) return slot->assignedNodesInternal().back();
  return node.lastChild();
}

namespace {
Node* adjacentSibling(const Node& node, bool forward) {
  if (node.isShadowRoot()) return nullptr;
  ContainerNode* p = node.parentNode();
  if (!p) return nullptr;
  if (shadowRootOf(*p)) {
    Element* slot = node.assignedSlotInternal();
    if (!slot) return nullptr;
    const auto& nodes = slot->assignedNodesInternal();
    auto it = std::find(nodes.begin(), nodes.end(), &node);
    if (it == nodes.end()) return nullptr;
    if (forward) return it + 1 == nodes.end() ? nullptr : *(it + 1);
    return it == nodes.begin() ? nullptr : *(it - 1);
  }
  if (slotWithAssignedNodes(*p)) return nullptr;
  return forward ? node.nextSibling() : node.previousSibling();
}
}  // namespace

Node* nextSibling(const Node& node) { return adjacentSibling(node, true); }
Node* previousSibling(const Node& node) { return adjacentSibling(node, false); }
Node* next(const Node& node, const Node* stayWithin) {
  if (Node* f = firstChild(node)) return f;
  return nextSkippingChildren(node, stayWithin);
}
Node* nextSkippingChildren(const Node& node, const Node* stayWithin) {
  if (&node == stayWithin) return nullptr;
  if (Node* s = nextSibling(node)) return s;
  for (ContainerNode* p = parent(node); p && p != stayWithin; p = parent(*p))
    if (Node* s = nextSibling(*p)) return s;
  return nullptr;
}
Element* parentElement(const Node& node) {
  ContainerNode* p = parent(node);
  while (p && !p->isElementNode()) p = parent(*p);
  return static_cast<Element*>(p);
}
Element* firstChildElement(const Node& node) {
  for (Node* c = firstChild(node); c; c = nextSibling(*c))
    if (c->isElementNode()) return static_cast<Element*>(c);
  return nullptr;
}
Element* nextSiblingElement(const Node& node) {
  for (Node* s = nextSibling(node); s; s = nextSibling(*s))
    if (s->isElementNode()) return static_cast<Element*>(s);
  return nullptr;
}
Element* previousSiblingElement(const Node& node) {
  for (Node* s = previousSibling(node); s; s = previousSibling(*s))
    if (s->isElementNode()) return static_cast<Element*>(s);
  return nullptr;
}
bool contains(const Node& ancestor, const Node& descendant) {
  for (const Node* n = &descendant; n; n = parent(*n))
    if (n == &ancestor) return true;
  return false;
}
bool isInFlatTree(const Node& node) {
  for (const Node* n = &node; n; n = parent(*n))
    if (n->isDocumentNode()) return true;
  return false;
}

}  // namespace FlatTreeTraversal

namespace ShadowIncludingTraversal {
// DOM §4.2.2 shadow-including tree order: a host, its shadow root's tree
// (author root, then the UA root), then its children.
Node* parent(const Node& node) {
  if (node.isShadowRoot()) return static_cast<const ShadowRoot&>(node).hostElement();
  return node.parentNode();
}
Node* next(const Node& node, const Node* stayWithin) {
  if (node.isElementNode()) {
    const Element& e = static_cast<const Element&>(node);
    if (ShadowRoot* r = e.authorShadowRoot()) return r;
    if (ShadowRoot* r = e.userAgentShadowRoot()) return r;
  }
  if (node.firstChild()) return node.firstChild();
  for (const Node* n = &node; n && n != stayWithin; n = parent(*n)) {
    if (n->isShadowRoot()) {
      Element* host = static_cast<const ShadowRoot*>(n)->hostElement();
      if (!host) return nullptr;
      if (n == host->authorShadowRoot() && host->userAgentShadowRoot()) return host->userAgentShadowRoot();
      if (Node* hostChild = host->firstChild()) return hostChild;
      continue;
    }
    if (n->nextSibling()) return n->nextSibling();
  }
  return nullptr;
}
}  // namespace ShadowIncludingTraversal

}  // namespace web::dom
