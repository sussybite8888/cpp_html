// ConstraintSpace: the immutable input of one layout pass of a box (docs/design/layout.md §5, LayoutNG's
// NGConstraintSpace). Sizes are in the box's own writing mode. Created by w0-layout; owned afterwards by
// layout-block-sizing.
#pragma once

#include <optional>

#include "layout/exclusions/exclusion_space.h"
#include "layout/geometry/logical.h"
#include "layout/layout_types.h"

namespace web::layout {

class AnchorQuery;

enum class AutoSizeBehavior : uint8_t { FitContent, StretchImplicit, StretchExplicit };
enum class FragmentationType : uint8_t { None, Columns, Pages };
enum class CacheSlot : uint8_t { Layout, Measure };
// What collapses through a box whose BFC block offset is not known yet: floats placed at the expected offset, and
// out-of-flow boxes whose static position depends on floats (LayoutNG's AdjoiningObjectTypes). A BFC offset that turns
// out differently means a relayout.
enum AdjoiningObjectTypes : uint8_t {
  kAdjoiningNone = 0,
  kAdjoiningFloatLeft = 1,
  kAdjoiningFloatRight = 2,
  kAdjoiningFloatBoth = 3,
  kAdjoiningInlineOutOfFlow = 4,
};

class ConstraintSpace {
 public:
  ConstraintSpace() = default;
  LogicalSize availableSize() const { return availableSize_; }  // in the parent's writing mode, converted to ours
  LogicalSize percentageResolutionSize() const { return percentageResolutionSize_; }
  LayoutUnit replacedPercentageResolutionBlockSize() const { return replacedPercentageBlockSize_; }
  // CSS Box 3 §4: percentage margins and padding resolve against the inline size of the containing block, in its own
  // writing mode. That is the block axis of an orthogonal flow root's own space.
  LayoutUnit marginPaddingPercentageBase() const {
    const LayoutUnit base = isOrthogonal_ ? percentageResolutionSize_.blockSize : percentageResolutionSize_.inlineSize;
    return base.clampNegativeToZero();
  }
  WritingDirectionMode writingDirection() const { return writingDirection_; }  // of this box
  bool isOrthogonalWritingModeRoot() const { return isOrthogonal_; }
  bool isFixedInlineSize() const { return isFixedInlineSize_; }
  bool isFixedBlockSize() const { return isFixedBlockSize_; }
  bool isInitialBlockSizeIndefinite() const { return isInitialBlockSizeIndefinite_; }
  AutoSizeBehavior inlineAutoBehavior() const { return inlineAutoBehavior_; }
  AutoSizeBehavior blockAutoBehavior() const { return blockAutoBehavior_; }
  bool isBlockAutoBehaviorStretch() const { return blockAutoBehavior_ != AutoSizeBehavior::FitContent; }
  bool isNewFormattingContext() const { return isNewFormattingContext_; }
  bool isAnonymous() const { return isAnonymous_; }
  bool isPaintedAtomically() const { return isPaintedAtomically_; }
  bool isTableCell() const { return isTableCell_; }
  const PhysicalBoxStrut& tableCellBorders() const { return tableCellBorders_; }
  bool hideTableCellIfEmpty() const { return hideTableCellIfEmpty_; }
  BfcOffset bfcOffset() const { return bfcOffset_; }
  std::optional<LayoutUnit> forcedBfcBlockOffset() const { return forcedBfcBlockOffset_; }
  std::optional<LayoutUnit> optimisticBfcBlockOffset() const { return optimisticBfcBlockOffset_; }
  // Where the box is believed to start in the BFC while its offset is not known: what floats go by until then.
  LayoutUnit expectedBfcBlockOffset() const {
    if (forcedBfcBlockOffset_) return *forcedBfcBlockOffset_;
    return optimisticBfcBlockOffset_ ? *optimisticBfcBlockOffset_ : bfcOffset_.blockOffset + marginStrut_.sum();
  }
  LayoutUnit clearanceOffset() const { return clearanceOffset_; }
  bool hasClearanceOffset() const { return clearanceOffset_ != LayoutUnit::min(); }
  const MarginStrut& marginStrut() const { return marginStrut_; }
  const ExclusionSpace& exclusionSpace() const { return exclusionSpace_; }
  bool hasFloats() const { return exclusionSpace_.hasFloats(); }
  uint8_t adjoiningObjectTypes() const { return adjoiningObjectTypes_; }
  bool ancestorHasClearancePastAdjoiningFloats() const { return ancestorHasClearancePastAdjoiningFloats_; }
  // The caller is a block flow that relays out a box returning LayoutResult::Status::BfcBlockOffsetResolved. Anyone else
  // gets a finished result: BlockNode::layout relays out for them.
  bool allowsBfcAbort() const { return allowsBfcAbort_; }
  // After enough passes a block flow takes the position it has, right or wrong, so that a result comes out in any case.
  bool bfcAbortForbidden() const { return bfcAbortForbidden_; }
  FragmentationType fragmentationType() const { return fragmentationType_; }
  LayoutUnit fragmentainerBlockSize() const { return fragmentainerBlockSize_; }
  LayoutUnit fragmentainerOffset() const { return fragmentainerOffset_; }
  bool isInsideBalancedColumns() const { return isInsideBalancedColumns_; }
  bool shouldPropagateChildBreakValues() const { return shouldPropagateChildBreakValues_; }
  BaselineAlgorithmType baselineAlgorithmType() const { return baselineAlgorithmType_; }
  CacheSlot cacheSlot() const { return cacheSlot_; }
  std::optional<int> lineClampCount() const { return lineClampCount_; }
  bool isHiddenForPaint() const { return isHiddenForPaint_; }  // past a line-clamp point
  // CSS Inline 3 §6.3 text-box-trim: the first or last formatted line of this box is at a trimming ancestor's edge.
  bool shouldTextBoxTrimStart() const { return textBoxTrimStart_; }
  bool shouldTextBoxTrimEnd() const { return textBoxTrimEnd_; }
  // CSS Sizing 4 §7.1: `height: stretch` leaves room for margins except those adjoining a parent that does not separate
  // them (no border or padding on that side, not a formatting context root).
  bool stretchIgnoresBlockStartMargin() const { return stretchIgnoresBlockStartMargin_; }
  bool stretchIgnoresBlockEndMargin() const { return stretchIgnoresBlockEndMargin_; }
  const AnchorQuery* anchorQueryForChildren() const { return anchorQuery_.query; }
  bool operator==(const ConstraintSpace&) const = default;  // cache key
  // Equal apart from where the box is in its BFC, and with `ignoringBlockSize` what it is told of the block size around
  // it (BlockNode::layout decides whether a result survives those).
  bool equalsIgnoringBfcPosition(const ConstraintSpace&, bool ignoringBlockSize) const;
  ConstraintSpace withoutBfcAbort() const {
    ConstraintSpace space = *this;
    space.allowsBfcAbort_ = false;
    return space;
  }
  ConstraintSpace withBfcAbortForbidden() const {
    ConstraintSpace space = *this;
    space.bfcAbortForbidden_ = true;
    return space;
  }
  ConstraintSpace withForcedBfcBlockOffset(LayoutUnit offset) const {
    ConstraintSpace space = *this;
    space.forcedBfcBlockOffset_ = offset;
    return space;
  }

 private:
  friend class ConstraintSpaceBuilder;
  LogicalSize availableSize_, percentageResolutionSize_;
  LayoutUnit replacedPercentageBlockSize_ = kIndefiniteSize;
  WritingDirectionMode writingDirection_;
  bool isOrthogonal_ = false, isFixedInlineSize_ = false, isFixedBlockSize_ = false,
       isInitialBlockSizeIndefinite_ = false, isNewFormattingContext_ = false, isAnonymous_ = false,
       isPaintedAtomically_ = false, isTableCell_ = false, hideTableCellIfEmpty_ = false,
       ancestorHasClearancePastAdjoiningFloats_ = false, isInsideBalancedColumns_ = false,
       shouldPropagateChildBreakValues_ = false, allowsBfcAbort_ = false, bfcAbortForbidden_ = false,
       isHiddenForPaint_ = false,
       textBoxTrimStart_ = false, textBoxTrimEnd_ = false, stretchIgnoresBlockStartMargin_ = false,
       stretchIgnoresBlockEndMargin_ = false;
  uint8_t adjoiningObjectTypes_ = kAdjoiningNone;
  AutoSizeBehavior inlineAutoBehavior_ = AutoSizeBehavior::FitContent;
  AutoSizeBehavior blockAutoBehavior_ = AutoSizeBehavior::FitContent;
  PhysicalBoxStrut tableCellBorders_;
  BfcOffset bfcOffset_;
  std::optional<LayoutUnit> forcedBfcBlockOffset_, optimisticBfcBlockOffset_;
  LayoutUnit clearanceOffset_ = LayoutUnit::min();
  MarginStrut marginStrut_;
  ExclusionSpace exclusionSpace_;
  FragmentationType fragmentationType_ = FragmentationType::None;
  LayoutUnit fragmentainerBlockSize_ = kIndefiniteSize, fragmentainerOffset_;
  BaselineAlgorithmType baselineAlgorithmType_ = BaselineAlgorithmType::Default;
  CacheSlot cacheSlot_ = CacheSlot::Layout;
  std::optional<int> lineClampCount_;
  // An input of OutOfFlowLayoutPart, not part of the cache key.
  struct NotAKey {
    const AnchorQuery* query = nullptr;
    bool operator==(const NotAKey&) const { return true; }
  } anchorQuery_;
};

class ConstraintSpaceBuilder {
 public:
  ConstraintSpaceBuilder(WritingMode parentWritingMode, WritingDirectionMode own, bool isNewFormattingContext);
  explicit ConstraintSpaceBuilder(const ConstraintSpace& parentSpace, WritingDirectionMode own,
                                  bool isNewFormattingContext);
  // Sizes are given in the parent's writing mode and converted when the writing modes are orthogonal.
  void setAvailableSize(LogicalSize);
  void setPercentageResolutionSize(LogicalSize);
  void setReplacedPercentageResolutionBlockSize(LayoutUnit v) { space_.replacedPercentageBlockSize_ = v; }
  void setIsFixedInlineSize(bool v) { (orthogonal() ? space_.isFixedBlockSize_ : space_.isFixedInlineSize_) = v; }
  void setIsFixedBlockSize(bool v) { (orthogonal() ? space_.isFixedInlineSize_ : space_.isFixedBlockSize_) = v; }
  void setIsInitialBlockSizeIndefinite(bool v) { space_.isInitialBlockSizeIndefinite_ = v; }
  void setInlineAutoBehavior(AutoSizeBehavior v) { space_.inlineAutoBehavior_ = v; }
  void setBlockAutoBehavior(AutoSizeBehavior v) { space_.blockAutoBehavior_ = v; }
  void setIsAnonymous(bool v) { space_.isAnonymous_ = v; }
  void setIsPaintedAtomically(bool v) { space_.isPaintedAtomically_ = v; }
  void setIsTableCell(bool v, const PhysicalBoxStrut& cellBorders, bool hideIfEmpty) {
    space_.isTableCell_ = v; space_.tableCellBorders_ = cellBorders; space_.hideTableCellIfEmpty_ = hideIfEmpty;
  }
  void setBfcOffset(BfcOffset v) { space_.bfcOffset_ = v; }
  void setForcedBfcBlockOffset(std::optional<LayoutUnit> v) { space_.forcedBfcBlockOffset_ = v; }
  void setOptimisticBfcBlockOffset(std::optional<LayoutUnit> v) { space_.optimisticBfcBlockOffset_ = v; }
  void setClearanceOffset(LayoutUnit v) { space_.clearanceOffset_ = v; }
  void setMarginStrut(const MarginStrut& v) { space_.marginStrut_ = v; }
  void setExclusionSpace(const ExclusionSpace& v) { space_.exclusionSpace_ = v; }
  void setAdjoiningObjectTypes(uint8_t v) { space_.adjoiningObjectTypes_ = v; }
  void setAncestorHasClearancePastAdjoiningFloats(bool v) { space_.ancestorHasClearancePastAdjoiningFloats_ = v; }
  void setAllowsBfcAbort(bool v) { space_.allowsBfcAbort_ = v; }
  void setFragmentationType(FragmentationType v) { space_.fragmentationType_ = v; }
  void setFragmentainerBlockSize(LayoutUnit v) { space_.fragmentainerBlockSize_ = v; }
  void setFragmentainerOffset(LayoutUnit v) { space_.fragmentainerOffset_ = v; }
  void setIsInsideBalancedColumns(bool v) { space_.isInsideBalancedColumns_ = v; }
  void setShouldPropagateChildBreakValues(bool v) { space_.shouldPropagateChildBreakValues_ = v; }
  void setBaselineAlgorithmType(BaselineAlgorithmType v) { space_.baselineAlgorithmType_ = v; }
  void setCacheSlot(CacheSlot v) { space_.cacheSlot_ = v; }
  void setLineClampCount(std::optional<int> v) { space_.lineClampCount_ = v; }
  void setIsHiddenForPaint(bool v) { space_.isHiddenForPaint_ = v; }
  void setShouldTextBoxTrim(bool start, bool end) { space_.textBoxTrimStart_ = start; space_.textBoxTrimEnd_ = end; }
  void setStretchIgnoresBlockMargins(bool start, bool end) {
    space_.stretchIgnoresBlockStartMargin_ = start;
    space_.stretchIgnoresBlockEndMargin_ = end;
  }
  // CSS Writing Modes 4 §7.3: what an orthogonal flow root's inline axis gets when its containing block's size in that
  // axis is indefinite (the smaller of a definite parent limit and the initial containing block).
  void setOrthogonalFallbackInlineSize(LayoutUnit v) { orthogonalFallback_ = v; }
  // Anchors available to out-of-flow descendants.
  void setAnchorQueryForChildren(const AnchorQuery* q) { space_.anchorQuery_.query = q; }
  ConstraintSpace toConstraintSpace() const;

 private:
  bool orthogonal() const { return space_.isOrthogonal_; }
  ConstraintSpace space_;
  std::optional<LayoutUnit> orthogonalFallback_;
};

}  // namespace web::layout
