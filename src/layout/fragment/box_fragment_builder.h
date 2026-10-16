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
  // Records child.box()->offsetInContainerFragment() once the physical offset is known (in toBoxFragment()) and
  // adopts the child's out-of-flow descendants.
  void addResult(const LayoutResult&, LogicalOffset);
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
  void setEndMarginStrut(MarginStrut v) { endMarginStrut_ = v; }
  void setIsSelfCollapsing() { isSelfCollapsing_ = true; }
  void setHasClearanceOrFloatDependency() { hasClearanceOrFloatDependency_ = true; }
  void setBreakToken(RefPtr<const BlockBreakToken> t) { breakToken_ = std::move(t); }
  void setBreakAppeal(BreakAppeal a) { breakAppeal_ = a; }
  void setConsumedBlockSize(LayoutUnit v) { consumedBlockSize_ = v; }
  void setIsMonolithic(bool v) { isMonolithic_ = v; }
  // Every algorithm calls it for its box children; toBoxFragment() also does so for children added via addResult.
  void propagateAnchorQuery(const PhysicalBoxFragment& child, PhysicalOffset childOffset);
  void setExtensionData(std::unique_ptr<FragmentExtensionData> d) { extensionData_ = std::move(d); }
  void setScrollableOverflow(PhysicalRect r) { scrollableOverflow_ = r; }
  void setInkOverflow(PhysicalRect r) { inkOverflow_ = r; }
  void setStatus(LayoutResult::Status s) { status_ = s; }
  void setBoxType(PhysicalBoxFragment::BoxType t) { boxType_ = t; }
  RefPtr<const LayoutResult> toBoxFragment();  // runs OutOfFlowLayoutPart if this box is a containing block

  // Accessors for algorithms and OutOfFlowLayoutPart.
  const LayoutInputNode& node() const { return node_; }
  const ConstraintSpace& space() const { return space_; }
  WritingDirectionMode writingDirection() const { return writingDirection_; }
  LayoutUnit inlineSize() const { return inlineSize_; }
  LayoutUnit fragmentBlockSize() const { return blockSize_; }
  const BoxStrut& borders() const { return borders_; }
  const BoxStrut& padding() const { return padding_; }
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

  LayoutInputNode node_;
  const ConstraintSpace& space_;
  WritingDirectionMode writingDirection_;
  LayoutUnit inlineSize_, blockSize_, intrinsicBlockSize_, consumedBlockSize_;
  BoxStrut borders_, padding_, scrollbars_;
  std::vector<Child> children_;
  std::vector<OutOfFlowCandidate> oofCandidates_;
  std::optional<LayoutUnit> firstBaseline_, lastBaseline_, bfcLineOffset_, bfcBlockOffset_;
  ExclusionSpace exclusionSpace_;
  MarginStrut endMarginStrut_;
  bool isSelfCollapsing_ = false, hasClearanceOrFloatDependency_ = false, isMonolithic_ = false;
  RefPtr<const BlockBreakToken> breakToken_;
  BreakAppeal breakAppeal_ = BreakAppeal::Perfect;
  std::unique_ptr<AnchorQuery> anchorQuery_;
  std::unique_ptr<FragmentExtensionData> extensionData_;
  std::optional<PhysicalRect> scrollableOverflow_, inkOverflow_;
  LayoutResult::Status status_ = LayoutResult::Status::Success;
  std::optional<PhysicalBoxFragment::BoxType> boxType_;
};

}  // namespace web::layout
