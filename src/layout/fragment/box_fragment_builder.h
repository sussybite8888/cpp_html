// BoxFragmentBuilder: accumulates logical children and converts them to physical in toBoxFragment()
// (docs/design/layout.md §6, LayoutNG's NGBoxFragmentBuilder). The builder never stores a style. toBoxFragment()
// records every child box's offsetInContainerFragment and runs OutOfFlowLayoutPart for the out-of-flow candidates
// whose containing block is this box. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "layout/constraint_space.h"
#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_input_node.h"
#include "layout/layout_result.h"
#include "layout/positioned/out_of_flow_layout_part.h"

namespace web::layout {

class LayoutInline;

class BoxFragmentBuilder {
 public:
  BoxFragmentBuilder(const LayoutInputNode&, const ConstraintSpace&, WritingDirectionMode);
  ~BoxFragmentBuilder();

  void setInlineSize(LayoutUnit v) { inlineSize_ = v; }
  void setFragmentBlockSize(LayoutUnit v) { blockSize_ = v; }
  void setIntrinsicBlockSize(LayoutUnit v) { intrinsicBlockSize_ = v; }
  void setBorders(const BoxStrut& v) { borders_ = v; }
  void setPadding(const BoxStrut& v) { padding_ = v; }
  void setScrollbars(const BoxStrut& v) { scrollbars_ = v; }
  // Records child.box()->offsetInContainerFragment() once the physical offset is known (in toBoxFragment()), adopts the
  // child's out-of-flow descendants and what else it propagates (percentage dependency, float dependency, anchors).
  // `offset` includes the relative offset, if any. `margins`, for an in-flow child, make its margin box count for the
  // end-side padding of a scroll container (CSS Overflow 3 §2.2); `relativeOffset` is taken off for that.
  void addResult(const LayoutResult&, LogicalOffset, const BoxStrut* margins = nullptr,
                 LogicalOffset relativeOffset = {});
  void addChild(RefPtr<const PhysicalFragment>, LogicalOffset);
  void addOutOfFlowChildCandidate(BlockNode, LogicalOffset staticPosition, StaticPositionEdges = {});
  void addOutOfFlowDescendant(const OutOfFlowCandidate&);  // propagated from a child result
  void addOutOfFlowInlineContainerCandidate(const LayoutInline&, LogicalRect containingRect);
  void setBaselines(std::optional<LayoutUnit> first, std::optional<LayoutUnit> last) {
    firstBaseline_ = first; lastBaseline_ = last;
  }
  void setExclusionSpace(ExclusionSpace v) { exclusionSpace_ = std::move(v); }
  void setBfcLineOffset(LayoutUnit v) { bfcLineOffset_ = v; }
  void setBfcBlockOffset(LayoutUnit v) { bfcBlockOffset_ = v; }
  void resetBfcBlockOffset() { bfcBlockOffset_.reset(); }
  void setEndMarginStrut(MarginStrut v) { endMarginStrut_ = v; }
  void setIsSelfCollapsing() { isSelfCollapsing_ = true; }
  void setHasClearanceOrFloatDependency() { hasClearanceOrFloatDependency_ = true; }
  void setIsPushedByFloats() { isPushedByFloats_ = true; hasClearanceOrFloatDependency_ = true; }
  void addAdjoiningObjectTypes(uint8_t v) { adjoiningObjectTypes_ |= v; }
  void resetAdjoiningObjectTypes() { adjoiningObjectTypes_ = kAdjoiningNone; }
  void setHasDescendantThatDependsOnPercentageBlockSize() { hasPercentageBlockSizeDescendant_ = true; }
  void clearHasDescendantThatDependsOnPercentageBlockSize() { hasPercentageBlockSizeDescendant_ = false; }
  void setLinesUntilClamp(std::optional<int> v) { linesUntilClamp_ = v; }
  void setEndsAtLineClamp() { endsAtLineClamp_ = true; }
  void setUntrimmedLinesBlockEnd(LayoutUnit v) { untrimmedLinesBlockEnd_ = v; }
  void setIsHiddenForPaint(bool v) { isHiddenForPaint_ = v; }  // the space says it to begin with
  void setAnnotationOverflow(LayoutUnit v) { annotationOverflow_ = v; }
  void setBreakToken(RefPtr<const BlockBreakToken> t) { breakToken_ = std::move(t); }
  void setBreakAppeal(BreakAppeal a) { breakAppeal_ = a; }
  void setConsumedBlockSize(LayoutUnit v) { consumedBlockSize_ = v; }
  void setIsMonolithic(bool v) { isMonolithic_ = v; }
  // Which fragment of the box this is (fragmentation).
  void setFragmentIndex(size_t v) { fragmentIndex_ = v; }
  void setIsFirstForNode(bool v) { isFirstForNode_ = v; }
  void setIsLastForNode(bool v) { isLastForNode_ = v; }
  // Merges the child's anchors, without those the child's anchor-scope keeps in (CSS Anchor Positioning 1 §2.3), and
  // adds the anchor-name of the child itself, in this box's coordinates. toBoxFragment() does it for every child box,
  // line boxes included: an algorithm has no need to call it, unless a fragment of its own goes in by another way.
  void propagateAnchorQuery(const PhysicalBoxFragment& child, PhysicalOffset childOffset);
  void setExtensionData(std::unique_ptr<FragmentExtensionData> d) { extensionData_ = std::move(d); }
  void setScrollableOverflow(PhysicalRect r) { scrollableOverflow_ = r; }
  void setInkOverflow(PhysicalRect r) { inkOverflow_ = r; }
  void setStatus(LayoutResult::Status s) { status_ = s; }
  void setBoxType(PhysicalBoxFragment::BoxType t) { boxType_ = t; }
  RefPtr<const LayoutResult> toBoxFragment();  // runs OutOfFlowLayoutPart if this box is a containing block
  // No fragment: the caller lays the box out again (a block flow, with the given BFC block offset forced).
  RefPtr<const LayoutResult> abort(LayoutResult::Status);

  // Accessors for algorithms and OutOfFlowLayoutPart.
  const LayoutInputNode& node() const { return node_; }
  const ConstraintSpace& space() const { return space_; }
  WritingDirectionMode writingDirection() const { return writingDirection_; }
  LayoutUnit inlineSize() const { return inlineSize_; }
  LayoutUnit fragmentBlockSize() const { return blockSize_; }
  const BoxStrut& borders() const { return borders_; }
  const BoxStrut& padding() const { return padding_; }
  const BoxStrut& scrollbars() const { return scrollbars_; }
  std::optional<LayoutUnit> bfcBlockOffset() const { return bfcBlockOffset_; }
  std::optional<LayoutUnit> bfcLineOffset() const { return bfcLineOffset_; }
  uint8_t adjoiningObjectTypes() const { return adjoiningObjectTypes_; }
  bool isPushedByFloats() const { return isPushedByFloats_; }
  std::optional<LayoutUnit> firstBaseline() const { return firstBaseline_; }
  std::optional<LayoutUnit> lastBaseline() const { return lastBaseline_; }
  std::vector<OutOfFlowCandidate>& outOfFlowCandidates() { return oofCandidates_; }
  size_t childCount() const { return children_.size(); }
  PhysicalSize physicalSize() const;

 private:
  struct Child {
    RefPtr<const PhysicalFragment> fragment;
    LogicalOffset offset;
  };
  void recordChildLocations(const PhysicalFragment&, PhysicalOffset);
  PhysicalBoxFragment::BoxType computeBoxType() const;
  void computeOverflow(const std::vector<PhysicalFragmentLink>&, PhysicalSize, const PhysicalBoxStrut& borders,
                       const PhysicalBoxStrut& padding, PhysicalRect* scrollable, PhysicalRect* ink) const;

  LayoutInputNode node_;
  const ConstraintSpace& space_;
  WritingDirectionMode writingDirection_;
  LayoutUnit inlineSize_, blockSize_, intrinsicBlockSize_, consumedBlockSize_, annotationOverflow_;
  BoxStrut borders_, padding_, scrollbars_;
  std::vector<Child> children_;
  std::vector<OutOfFlowCandidate> oofCandidates_;
  std::optional<LayoutUnit> firstBaseline_, lastBaseline_, bfcLineOffset_, bfcBlockOffset_;
  ExclusionSpace exclusionSpace_;
  MarginStrut endMarginStrut_;
  bool isSelfCollapsing_ = false, hasClearanceOrFloatDependency_ = false, isMonolithic_ = false,
       isPushedByFloats_ = false, hasPercentageBlockSizeDescendant_ = false,
       isHiddenForPaint_ = false, isFirstForNode_ = true, isLastForNode_ = true;
  uint8_t adjoiningObjectTypes_ = kAdjoiningNone;
  std::optional<int> linesUntilClamp_;
  bool endsAtLineClamp_ = false;
  std::vector<std::pair<const LayoutBox*, StaticPosition>> outOfFlowChildren_;
  std::optional<LayoutUnit> untrimmedLinesBlockEnd_;
  size_t fragmentIndex_ = 0;
  RefPtr<const BlockBreakToken> breakToken_;
  BreakAppeal breakAppeal_ = BreakAppeal::Perfect;
  std::unique_ptr<AnchorQuery> anchorQuery_;
  std::unique_ptr<FragmentExtensionData> extensionData_;
  std::optional<PhysicalRect> scrollableOverflow_, inkOverflow_;
  std::optional<LogicalRect> inflowBounds_;
  LayoutResult::Status status_ = LayoutResult::Status::Success;
  std::optional<PhysicalBoxFragment::BoxType> boxType_;
};

}  // namespace web::layout
