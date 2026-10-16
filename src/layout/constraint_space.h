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

class ConstraintSpace {
 public:
  ConstraintSpace() = default;
  LogicalSize availableSize() const { return availableSize_; }  // in the parent's writing mode, converted to ours
  LogicalSize percentageResolutionSize() const { return percentageResolutionSize_; }
  LayoutUnit replacedPercentageResolutionBlockSize() const { return replacedPercentageBlockSize_; }
  WritingDirectionMode writingDirection() const { return writingDirection_; }  // of this box
  bool isOrthogonalWritingModeRoot() const { return isOrthogonal_; }
  bool isFixedInlineSize() const { return isFixedInlineSize_; }
  bool isFixedBlockSize() const { return isFixedBlockSize_; }
  bool isInitialBlockSizeIndefinite() const { return isInitialBlockSizeIndefinite_; }
  AutoSizeBehavior inlineAutoBehavior() const { return inlineAutoBehavior_; }
  AutoSizeBehavior blockAutoBehavior() const { return blockAutoBehavior_; }
  bool isNewFormattingContext() const { return isNewFormattingContext_; }
  bool isAnonymous() const { return isAnonymous_; }
  bool isPaintedAtomically() const { return isPaintedAtomically_; }
  bool isTableCell() const { return isTableCell_; }
  const PhysicalBoxStrut& tableCellBorders() const { return tableCellBorders_; }
  bool hideTableCellIfEmpty() const { return hideTableCellIfEmpty_; }
  BfcOffset bfcOffset() const { return bfcOffset_; }
  std::optional<LayoutUnit> forcedBfcBlockOffset() const { return forcedBfcBlockOffset_; }
  std::optional<LayoutUnit> optimisticBfcBlockOffset() const { return optimisticBfcBlockOffset_; }
  LayoutUnit clearanceOffset() const { return clearanceOffset_; }
  const MarginStrut& marginStrut() const { return marginStrut_; }
  const ExclusionSpace& exclusionSpace() const { return exclusionSpace_; }
  bool ancestorHasClearancePastAdjoiningFloats() const { return ancestorHasClearancePastAdjoiningFloats_; }
  FragmentationType fragmentationType() const { return fragmentationType_; }
  LayoutUnit fragmentainerBlockSize() const { return fragmentainerBlockSize_; }
  LayoutUnit fragmentainerOffset() const { return fragmentainerOffset_; }
  bool isInsideBalancedColumns() const { return isInsideBalancedColumns_; }
  bool shouldPropagateChildBreakValues() const { return shouldPropagateChildBreakValues_; }
  BaselineAlgorithmType baselineAlgorithmType() const { return baselineAlgorithmType_; }
  CacheSlot cacheSlot() const { return cacheSlot_; }
  std::optional<int> lineClampCount() const { return lineClampCount_; }
  const AnchorQuery* anchorQueryForChildren() const { return anchorQuery_.query; }
  bool operator==(const ConstraintSpace&) const = default;  // cache key

 private:
  friend class ConstraintSpaceBuilder;
  LogicalSize availableSize_, percentageResolutionSize_;
  LayoutUnit replacedPercentageBlockSize_ = kIndefiniteSize;
  WritingDirectionMode writingDirection_;
  bool isOrthogonal_ = false, isFixedInlineSize_ = false, isFixedBlockSize_ = false,
       isInitialBlockSizeIndefinite_ = false, isNewFormattingContext_ = false, isAnonymous_ = false,
       isPaintedAtomically_ = false, isTableCell_ = false, hideTableCellIfEmpty_ = false,
       ancestorHasClearancePastAdjoiningFloats_ = false, isInsideBalancedColumns_ = false,
       shouldPropagateChildBreakValues_ = false;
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
  void setAncestorHasClearancePastAdjoiningFloats(bool v) { space_.ancestorHasClearancePastAdjoiningFloats_ = v; }
  void setFragmentationType(FragmentationType v) { space_.fragmentationType_ = v; }
  void setFragmentainerBlockSize(LayoutUnit v) { space_.fragmentainerBlockSize_ = v; }
  void setFragmentainerOffset(LayoutUnit v) { space_.fragmentainerOffset_ = v; }
  void setIsInsideBalancedColumns(bool v) { space_.isInsideBalancedColumns_ = v; }
  void setShouldPropagateChildBreakValues(bool v) { space_.shouldPropagateChildBreakValues_ = v; }
  void setBaselineAlgorithmType(BaselineAlgorithmType v) { space_.baselineAlgorithmType_ = v; }
  void setCacheSlot(CacheSlot v) { space_.cacheSlot_ = v; }
  void setLineClampCount(std::optional<int> v) { space_.lineClampCount_ = v; }
  // Anchors available to out-of-flow descendants.
  void setAnchorQueryForChildren(const AnchorQuery* q) { space_.anchorQuery_.query = q; }
  ConstraintSpace toConstraintSpace() const { return space_; }

 private:
  bool orthogonal() const { return space_.isOrthogonal_; }
  ConstraintSpace space_;
};

}  // namespace web::layout
