// ConstraintSpace construction (docs/design/layout.md §5, §7).
// Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/constraint_space.h"

namespace web::layout {

ConstraintSpaceBuilder::ConstraintSpaceBuilder(WritingMode parentWritingMode, WritingDirectionMode own,
                                               bool isNewFormattingContext) {
  space_.writingDirection_ = own;
  // CSS Writing Modes 4 §7.3: a box whose block axis is perpendicular to its parent's is an orthogonal flow root,
  // which always establishes an independent formatting context.
  space_.isOrthogonal_ = gfx::isHorizontal(parentWritingMode) != own.isHorizontal();
  space_.isNewFormattingContext_ = isNewFormattingContext || space_.isOrthogonal_;
}

ConstraintSpaceBuilder::ConstraintSpaceBuilder(const ConstraintSpace& parent, WritingDirectionMode own,
                                               bool isNewFormattingContext)
    : ConstraintSpaceBuilder(parent.writingDirection().mode, own, isNewFormattingContext) {
  // Fragmentation state is inherited from the parent space (CSS Fragmentation 3 §2).
  space_.fragmentationType_ = parent.fragmentationType();
  space_.fragmentainerBlockSize_ = parent.fragmentainerBlockSize();
  space_.isInsideBalancedColumns_ = parent.isInsideBalancedColumns();
  space_.anchorQuery_.query = parent.anchorQueryForChildren();
}

void ConstraintSpaceBuilder::setAvailableSize(LogicalSize s) {
  space_.availableSize_ = orthogonal() ? LogicalSize{s.blockSize, s.inlineSize} : s;
}

void ConstraintSpaceBuilder::setPercentageResolutionSize(LogicalSize s) {
  space_.percentageResolutionSize_ = orthogonal() ? LogicalSize{s.blockSize, s.inlineSize} : s;
}

}  // namespace web::layout
