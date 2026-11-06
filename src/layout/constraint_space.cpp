// ConstraintSpace construction (docs/design/layout.md §5, §7).
// Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/constraint_space.h"

namespace web::layout {

bool ConstraintSpace::equalsIgnoringBfcPosition(const ConstraintSpace& o, bool ignoringBlockSize) const {
  ConstraintSpace other = o;
  other.bfcOffset_ = bfcOffset_;
  other.marginStrut_ = marginStrut_;
  other.forcedBfcBlockOffset_ = forcedBfcBlockOffset_;
  other.optimisticBfcBlockOffset_ = optimisticBfcBlockOffset_;
  other.clearanceOffset_ = clearanceOffset_;
  other.exclusionSpace_ = exclusionSpace_;
  other.adjoiningObjectTypes_ = adjoiningObjectTypes_;
  other.ancestorHasClearancePastAdjoiningFloats_ = ancestorHasClearancePastAdjoiningFloats_;
  if (ignoringBlockSize) {
    other.availableSize_.blockSize = availableSize_.blockSize;
    other.percentageResolutionSize_.blockSize = percentageResolutionSize_.blockSize;
    other.replacedPercentageBlockSize_ = replacedPercentageBlockSize_;
  }
  return *this == other;
}

ConstraintSpaceBuilder::ConstraintSpaceBuilder(WritingMode parentWritingMode, WritingDirectionMode own,
                                               bool isNewFormattingContext) {
  space_.writingDirection_ = own;
  // CSS Writing Modes 4 §7.3: a box whose block axis is perpendicular to its parent's is an orthogonal flow root. Any
  // box with another writing mode establishes an independent formatting context (§3.2, Blink's IsWritingModeRoot).
  space_.isOrthogonal_ = gfx::isHorizontal(parentWritingMode) != own.isHorizontal();
  space_.isNewFormattingContext_ = isNewFormattingContext || parentWritingMode != own.mode;
}

ConstraintSpaceBuilder::ConstraintSpaceBuilder(const ConstraintSpace& parent, WritingDirectionMode own,
                                               bool isNewFormattingContext)
    : ConstraintSpaceBuilder(parent.writingDirection().mode, own, isNewFormattingContext) {
  // Fragmentation state is inherited from the parent space (CSS Fragmentation 3 §2). What a measuring pass lays out is
  // part of the measurement: the whole subtree keeps out of the boxes' layout results.
  space_.fragmentationType_ = parent.fragmentationType();
  space_.fragmentainerBlockSize_ = parent.fragmentainerBlockSize();
  space_.isInsideBalancedColumns_ = parent.isInsideBalancedColumns();
  space_.anchorQuery_.query = parent.anchorQueryForChildren();
  space_.cacheSlot_ = parent.cacheSlot();
  space_.isHiddenForPaint_ = parent.isHiddenForPaint();
  space_.bfcAbortForbidden_ = parent.bfcAbortForbidden();
}

void ConstraintSpaceBuilder::setAvailableSize(LogicalSize s) {
  space_.availableSize_ = orthogonal() ? LogicalSize{s.blockSize, s.inlineSize} : s;
}

void ConstraintSpaceBuilder::setPercentageResolutionSize(LogicalSize s) {
  space_.percentageResolutionSize_ = orthogonal() ? LogicalSize{s.blockSize, s.inlineSize} : s;
}

ConstraintSpace ConstraintSpaceBuilder::toConstraintSpace() const {
  ConstraintSpace space = space_;
  if (orthogonal() && orthogonalFallback_) {
    if (space.availableSize_.inlineSize == kIndefiniteSize) space.availableSize_.inlineSize = *orthogonalFallback_;
    if (space.percentageResolutionSize_.inlineSize == kIndefiniteSize)
      space.percentageResolutionSize_.inlineSize = *orthogonalFallback_;
  }
  return space;
}

}  // namespace web::layout
