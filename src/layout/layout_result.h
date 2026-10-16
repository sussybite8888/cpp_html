// LayoutResult: the immutable output of one layout pass (docs/design/layout.md §6, LayoutNG's NGLayoutResult).
// Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "layout/constraint_space.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/positioned/out_of_flow_layout_part.h"

namespace web::layout {

class LayoutResult final : public RefCounted<LayoutResult> {
 public:
  enum class Status : uint8_t { Success, BfcBlockOffsetResolved, NeedsEarlierBreak, OutOfFragmentainerSpace,
                                NeedsRelayoutWithNoForcedTruncateAtLineClamp };
  struct Init {
    Status status = Status::Success;
    RefPtr<const PhysicalBoxFragment> fragment;
    ConstraintSpace space;  // the space this result was produced for (cache key)
    ExclusionSpace exclusionSpace;
    std::optional<LayoutUnit> bfcLineOffset, bfcBlockOffset;
    MarginStrut endMarginStrut;
    LayoutUnit intrinsicBlockSize;
    bool isSelfCollapsing = false, hasDescendantThatDependsOnPercentageBlockSize = false,
         hasClearanceOrFloatDependency = false;
    LayoutUnit annotationOverflow;
    BreakAppeal breakAppeal = BreakAppeal::Perfect;
    // Out-of-flow descendants whose containing block is an ancestor; static positions are relative to this box.
    std::vector<OutOfFlowCandidate> outOfFlowDescendants;
  };
  static RefPtr<const LayoutResult> create(Init init) { return adoptRef(new LayoutResult(std::move(init))); }
  // Same result with a new space and BFC block offset (re-offset reuse, layout.md §7).
  static RefPtr<const LayoutResult> cloneWithSpace(const LayoutResult&, const ConstraintSpace&);

  Status status() const { return init_.status; }
  const PhysicalBoxFragment& fragment() const { return *init_.fragment; }
  RefPtr<const PhysicalBoxFragment> fragmentRef() const { return init_.fragment; }
  const ExclusionSpace& exclusionSpace() const { return init_.exclusionSpace; }
  std::optional<LayoutUnit> bfcLineOffset() const { return init_.bfcLineOffset; }
  std::optional<LayoutUnit> bfcBlockOffset() const { return init_.bfcBlockOffset; }
  const MarginStrut& endMarginStrut() const { return init_.endMarginStrut; }
  LayoutUnit intrinsicBlockSize() const { return init_.intrinsicBlockSize; }
  bool isSelfCollapsing() const { return init_.isSelfCollapsing; }
  bool hasDescendantThatDependsOnPercentageBlockSize() const {
    return init_.hasDescendantThatDependsOnPercentageBlockSize;
  }
  bool hasClearanceOrFloatDependency() const { return init_.hasClearanceOrFloatDependency; }
  LayoutUnit annotationOverflow() const { return init_.annotationOverflow; }
  BreakAppeal breakAppeal() const { return init_.breakAppeal; }
  const ConstraintSpace& constraintSpace() const { return init_.space; }
  const std::vector<OutOfFlowCandidate>& outOfFlowDescendants() const { return init_.outOfFlowDescendants; }

 private:
  explicit LayoutResult(Init init) : init_(std::move(init)) {}
  Init init_;
};

}  // namespace web::layout
