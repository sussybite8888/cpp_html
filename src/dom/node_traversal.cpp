#include "dom/node_traversal.h"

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

namespace {
// Returns the slot a node is assigned to when its parent is a shadow host.
Element* assignedSlot(const Node& node) {
  ContainerNode* parent = node.parentNode();
  if (!parent || !parent->isElementNode()) return nullptr;
  ShadowRoot* root = static_cast<Element*>(parent)->authorShadowRoot();
  if (!root) root = static_cast<Element*>(parent)->userAgentShadowRoot();
  if (!root) return nullptr;
  if (root->slotAssignmentDirty()) root->recalcSlotAssignment();
  return root->assignedSlotFor(node);
}
ShadowRoot* shadowRootOf(const Node& node) {
  if (!node.isElementNode()) return nullptr;
  const Element& e = static_cast<const Element&>(node);
  if (ShadowRoot* r = e.authorShadowRoot()) return r;
  return e.userAgentShadowRoot();
}
}  // namespace

ContainerNode* parent(const Node& node) {
  if (node.isShadowRoot()) return &static_cast<const ShadowRoot&>(node).host();
  ContainerNode* p = node.parentNode();
  if (!p) return nullptr;
  if (p->isElementNode() && shadowRootOf(*p)) {
    Element* slot = assignedSlot(node);
    return slot;  // unassigned light children are not in the flat tree
  }
  if (p->isElementNode() && static_cast<Element*>(p)->isSlotElement()) {
    // Fallback content of a slot shows only when the slot has no assigned nodes.
    ShadowRoot* root = p->containingShadowRoot();
    if (root && !root->isUserAgent()) {
      if (root->slotAssignmentDirty()) root->recalcSlotAssignment();
    }
    return p;
  }
  return p;
}

std::vector<Node*> children(const Node& node) {
  std::vector<Node*> out;
  if (ShadowRoot* root = shadowRootOf(node)) {
    for (Node* c = root->firstChild(); c; c = c->nextSibling()) out.push_back(c);
    return out;
  }
  if (node.isElementNode() && static_cast<const Element&>(node).isSlotElement()) {
    ShadowRoot* root = node.containingShadowRoot();
    if (root) {
      if (root->slotAssignmentDirty()) root->recalcSlotAssignment();
      bool any = false;
      for (Node* c = root->host().firstChild(); c; c = c->nextSibling())
        if (root->assignedSlotFor(*c) == &node) {
          out.push_back(c);
          any = true;
        }
      if (any) return out;
    }
  }
  for (Node* c = node.firstChild(); c; c = c->nextSibling()) out.push_back(c);
  return out;
}

Node* firstChild(const Node& node) {
  auto c = children(node);
  return c.empty() ? nullptr : c.front();
}
Node* lastChild(const Node& node) {
  auto c = children(node);
  return c.empty() ? nullptr : c.back();
}
Node* nextSibling(const Node& node) {
  ContainerNode* p = parent(node);
  if (!p) return nullptr;
  auto c = children(*p);
  for (size_t i = 0; i < c.size(); ++i)
    if (c[i] == &node) return i + 1 < c.size() ? c[i + 1] : nullptr;
  return nullptr;
}
Node* previousSibling(const Node& node) {
  ContainerNode* p = parent(node);
  if (!p) return nullptr;
  auto c = children(*p);
  for (size_t i = 0; i < c.size(); ++i)
    if (c[i] == &node) return i > 0 ? c[i - 1] : nullptr;
  return nullptr;
}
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
  for (Node* c : children(node))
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
Node* parent(const Node& node) {
  if (node.isShadowRoot()) return &static_cast<const ShadowRoot&>(node).host();
  return node.parentNode();
}
Node* next(const Node& node, const Node* stayWithin) {
  if (node.isElementNode()) {
    const Element& e = static_cast<const Element&>(node);
    if (ShadowRoot* r = e.authorShadowRoot()) return r;
  }
  if (node.firstChild()) return node.firstChild();
  for (const Node* n = &node; n && n != stayWithin; n = parent(*n)) {
    if (n->isShadowRoot()) {
      if (Node* hostChild = static_cast<const ShadowRoot*>(n)->host().firstChild()) return hostChild;
      continue;
    }
    if (n->nextSibling()) return n->nextSibling();
  }
  return nullptr;
}
}  // namespace ShadowIncludingTraversal

}  // namespace web::dom
