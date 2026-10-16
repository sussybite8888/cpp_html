// Foreign layout registries and the Foreign formatting context entry point (docs/design/layout.md §2, §13).
// Created by w0-layout; owned afterwards by layout-tree.
#include "layout/foreign_layout.h"

#include <map>

#include "layout/layout_algorithm.h"
#include "layout/layout_input_node.h"
#include "layout/layout_object.h"

namespace web::layout {

namespace {
std::map<AtomicString, ForeignLayoutFactory>& factories() {
  static std::map<AtomicString, ForeignLayoutFactory> m;
  return m;
}
std::map<AtomicString, ForeignGeometryProvider*>& providers() {
  static std::map<AtomicString, ForeignGeometryProvider*> m;
  return m;
}
}  // namespace

void registerLayoutObjectFactory(const AtomicString& ns, ForeignLayoutFactory f) { factories()[ns] = f; }

ForeignLayoutFactory layoutObjectFactoryFor(const AtomicString& ns) {
  auto it = factories().find(ns);
  return it == factories().end() ? nullptr : it->second;
}

void registerForeignGeometryProvider(const AtomicString& ns, ForeignGeometryProvider* p) { providers()[ns] = p; }

ForeignGeometryProvider* foreignGeometryProviderFor(const LayoutObject& o) {
  const dom::Node* n = o.node();
  if (!n || !n->isElementNode()) return nullptr;
  auto it = providers().find(static_cast<const dom::Element*>(n)->namespaceURI());
  return it == providers().end() ? nullptr : it->second;
}

RefPtr<const LayoutResult> layoutForeign(const BlockNode& node, const ConstraintSpace& space,
                                         const BlockBreakToken* token) {
  if (ForeignLayoutAlgorithm* a = node.box()->foreignLayoutAlgorithm()) return a->layout(node, space);
  return node.isReplaced() ? layoutReplaced(node, space, token) : layoutBlockFlow(node, space, token);
}

MinMaxSizesResult computeMinMaxSizesForeign(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType t) {
  if (ForeignLayoutAlgorithm* a = node.box()->foreignLayoutAlgorithm()) return a->computeMinMaxSizes(node, space, t);
  return node.isReplaced() ? computeMinMaxSizesReplaced(node, space, t) : computeMinMaxSizesBlockFlow(node, space, t);
}

}  // namespace web::layout
