// Tree traversal helpers: light tree (NodeTraversal/ElementTraversal),
// shadow-including tree, and the flat tree (FlatTreeTraversal) that style
// and layout use. All are O(1) step functions with no allocation.
#pragma once

#include "dom/element.h"
#include "dom/node.h"

namespace web::dom {

namespace NodeTraversal {
// Pre-order next within the subtree rooted at `stayWithin` (null = whole tree).
Node* next(const Node& node, const Node* stayWithin = nullptr);
Node* nextSkippingChildren(const Node& node, const Node* stayWithin = nullptr);
Node* previous(const Node& node, const Node* stayWithin = nullptr);
Node* previousPostOrder(const Node& node, const Node* stayWithin = nullptr);
Node* nextPostOrder(const Node& node, const Node* stayWithin = nullptr);
Node* lastWithin(const Node& node);  // deepest last descendant
inline Node* firstWithin(const Node& node) { return node.firstChild(); }
Node* childAt(const ContainerNode& parent, unsigned index);
unsigned index(const Node& node);  // index among siblings
Node* commonAncestor(const Node& a, const Node& b);
bool precedes(const Node& a, const Node& b);  // tree order
}  // namespace NodeTraversal

namespace ElementTraversal {
Element* firstChild(const Node& parent);
Element* lastChild(const Node& parent);
Element* nextSibling(const Node& node);
Element* previousSibling(const Node& node);
Element* next(const Node& node, const Node* stayWithin = nullptr);  // pre-order element
Element* nextSkippingChildren(const Node& node, const Node* stayWithin = nullptr);
Element* previous(const Node& node, const Node* stayWithin = nullptr);
Element* firstWithin(const Node& root);
Element* lastWithin(const Node& root);
}  // namespace ElementTraversal

// Flat tree (CSS Scoping §3.1): shadow roots replace their hosts' children,
// slots are replaced by their assigned nodes (or fallback children).
namespace FlatTreeTraversal {
ContainerNode* parent(const Node& node);  // flat-tree parent (slot's host's shadow root, etc.)
Node* firstChild(const Node& node);
Node* lastChild(const Node& node);
Node* nextSibling(const Node& node);
Node* previousSibling(const Node& node);
Node* next(const Node& node, const Node* stayWithin = nullptr);  // pre-order
Node* nextSkippingChildren(const Node& node, const Node* stayWithin = nullptr);
Element* parentElement(const Node& node);
Element* firstChildElement(const Node& node);
Element* nextSiblingElement(const Node& node);
Element* previousSiblingElement(const Node& node);
bool contains(const Node& ancestor, const Node& descendant);
// Children of `node` in flat tree order, materialized (for layout tree building).
std::vector<Node*> children(const Node& node);
// Whether node participates in the flat tree (not an unassigned slottable, etc.)
bool isInFlatTree(const Node& node);
}  // namespace FlatTreeTraversal

// Shadow-including traversal (DOM §4.2.2): descends into shadow roots.
namespace ShadowIncludingTraversal {
Node* next(const Node& node, const Node* stayWithin = nullptr);
Node* parent(const Node& node);  // shadow root -> host
}  // namespace ShadowIncludingTraversal

}  // namespace web::dom
