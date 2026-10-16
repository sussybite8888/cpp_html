// The layout side of container queries (docs/design/layout.md §11, style.md §9). Declaration and call site in
// BlockNode::layout by w0-layout; body by style-layout-container-queries.
#pragma once

namespace web::style {
class ComputedStyle;
}

namespace web::layout {

class BlockNode;
class ConstraintSpace;

struct ContainerLayoutHook {
  // Called by BlockNode::layout for size containers before child layout. Computes the container's size from the
  // space (inline size always; block size for container-type: size), calls
  // style::StyleEngine::recalcStyleForContainer(element, ContainerSize), runs LayoutTreeBuilder::update on the
  // returned changes and clears the subtree's layout caches. Invariant: the caller re-enumerates children afterwards.
  static void run(const BlockNode& container, const ConstraintSpace&);
};

// container-type: size | inline-size (CSS Conditional 5 §2.1); ComputedStyle::isSizeContainer() is requested from
// style (contract change), until then read from the generic computed value.
bool isSizeContainer(const style::ComputedStyle&);

}  // namespace web::layout
