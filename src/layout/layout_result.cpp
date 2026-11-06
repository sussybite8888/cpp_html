// LayoutResult (docs/design/layout.md §6). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/layout_result.h"

namespace web::layout {

RefPtr<const LayoutResult> LayoutResult::cloneWithSpace(const LayoutResult& other, const ConstraintSpace& space) {
  Init init = other.init_;
  const ConstraintSpace& old = other.init_.space;
  init.space = space;
  if (!space.isNewFormattingContext()) {
    // Re-offset reuse: the box moved in its BFC with nothing depending on where it is (BlockNode::layout checked that),
    // so what it placed in the BFC moves along.
    const LayoutUnit delta = space.expectedBfcBlockOffset() - old.expectedBfcBlockOffset();
    if (init.bfcBlockOffset) init.bfcBlockOffset = *init.bfcBlockOffset + delta;
    if (delta != LayoutUnit() && init.exclusionSpace.hasFloats()) init.exclusionSpace = init.exclusionSpace.movedBy(delta);
    init.bfcLineOffset = space.bfcOffset().lineOffset;
  }
  return create(std::move(init));
}

RefPtr<const LayoutResult> LayoutResult::cloneWithFragment(const LayoutResult& previous, const LayoutResult& fresh) {
  Init init = previous.init_;
  init.fragment = fresh.init_.fragment;
  init.outOfFlowDescendants = fresh.init_.outOfFlowDescendants;
  return create(std::move(init));
}

}  // namespace web::layout
