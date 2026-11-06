// Block flow (CSS 2.1 §8.3.1, §9.4.1, §9.5, §10; docs/design/layout.md §9), after Blink's BlockLayoutAlgorithm: children
// are placed one by one with the margins pending in a MarginStrut. A box does not know where it is in its block
// formatting context until something solid ends the collapsing of its start margin, so floats go by the offset it
// expects until then, and when the real one turns out to be different the box aborts (Status::BfcBlockOffsetResolved)
// and is laid out again with that offset forced. Inline content goes line by line through InlineLinesLayouter, this
// class being its InlineLayoutClient. Owned by layout-block-sizing.
#pragma once

#include <optional>

#include "layout/fragment/box_fragment_builder.h"
#include "layout/inline/lines/inline_lines.h"
#include "layout/layout_object.h"

namespace web::layout {

class BlockLayoutAlgorithm final : public InlineLayoutClient {
 public:
  BlockLayoutAlgorithm(const BlockNode&, const ConstraintSpace&, const BlockBreakToken*, LayoutUnit firstLinePush);
  RefPtr<const LayoutResult> layout();
  // CSS Lists 3 §3.5: a marker taller than the first line above its baseline pushes the line down. A committed line
  // cannot move, so the box is laid out once more with this push.
  std::optional<LayoutUnit> firstLinePushNeeded() const { return firstLinePushNeeded_; }

  // InlineLayoutClient and LineFloatHandler: offsets are in the fragment being built (see inline_lines.h).
  LayoutUnit floatInlineSize(LayoutBox&) override;
  std::optional<LineLayoutOpportunity> placeFloatOnLine(LayoutBox&, LayoutUnit usedInlineSize,
                                                        const LineLayoutOpportunity& current) override;
  std::vector<LineOpportunityBand> lineOpportunities(LayoutUnit blockOffset, LayoutUnit availableInlineSize) override;
  LineLayoutOpportunity lineOpportunityIn(const LineOpportunityBand&, LayoutUnit lineBlockSize,
                                          LayoutUnit blockDelta) override;
  bool isBlockDeltaBelowShapes(const LineOpportunityBand&, LayoutUnit blockDelta) override;
  void placeFloatAfterLine(LayoutBox&, LayoutUnit nextLineBlockOffset) override;

 private:
  enum class Status : uint8_t { Success, Abort };
  struct PreviousInflowPosition {
    LayoutUnit logicalBlockOffset;
    MarginStrut marginStrut;
    bool selfCollapsingChildHadClearance = false;
  };
  struct InflowChildData {
    BfcOffset bfcOffsetEstimate;
    MarginStrut marginStrut;
    BoxStrut margins;
  };
  struct NewFormattingContextPlacement {
    RefPtr<const LayoutResult> result;
    BfcOffset bfcOffset;
    BoxStrut margins;  // the auto ones resolved
  };

  // BFC offsets.
  bool isBfcResolved() const { return builder_.bfcBlockOffset().has_value(); }
  LayoutUnit bfcBlockOffset() const { return builder_.bfcBlockOffset().value_or(space_.bfcOffset().blockOffset); }
  // What logical block offsets in this fragment count from.
  LayoutUnit fragmentBfcBlockOffset() const { return builder_.bfcBlockOffset().value_or(space_.expectedBfcBlockOffset()); }
  LayoutUnit contentLineLeft() const { return space_.bfcOffset().lineOffset + bsp_.lineLeft(wd_.direction); }
  LayoutUnit nextBorderEdge(const PreviousInflowPosition& p) const {
    return bfcBlockOffset() + p.logicalBlockOffset + p.marginStrut.sum();
  }
  bool resolveBfcBlockOffset(PreviousInflowPosition&, LayoutUnit bfcBlockOffset, std::optional<LayoutUnit> forced);
  bool resolveBfcBlockOffset(PreviousInflowPosition& p) {
    return resolveBfcBlockOffset(p, nextBorderEdge(p), space_.forcedBfcBlockOffset());
  }
  LogicalOffset logicalFromBfc(BfcOffset, LayoutUnit childInlineSize) const;

  // Children.
  Status layoutChildren(PreviousInflowPosition&);
  Status handleBlockChild(LayoutBox&, PreviousInflowPosition&);
  Status handleInflow(LayoutBox&, PreviousInflowPosition&);
  Status finishInflow(LayoutBox&, const ConstraintSpace&, bool hasClearancePastAdjoiningFloats,
                      RefPtr<const LayoutResult>, InflowChildData&, PreviousInflowPosition&);
  Status handleNewFormattingContext(LayoutBox&, PreviousInflowPosition&);
  NewFormattingContextPlacement layoutNewFormattingContext(LayoutBox&, const InflowChildData&, BfcOffset origin,
                                                           bool abortIfCleared);
  Status handleInlineChildren(InlineNode, PreviousInflowPosition&);
  void handleOutOfFlow(LayoutBox&, const PreviousInflowPosition&);
  void handleFloat(LayoutBox&, const PreviousInflowPosition&);
  void placeFloat(LayoutBox&, BfcOffset origin);
  ConstraintSpace floatSpace(LayoutBox&) const;
  bool hasClearancePastAdjoiningFloats(uint8_t adjoining, const style::ComputedStyle& child) const;
  InflowChildData computeChildData(const PreviousInflowPosition&, LayoutBox&, bool isNewFc);
  BoxStrut calculateMargins(LayoutBox&, bool isNewFc) const;
  ConstraintSpace createChildSpace(LayoutBox&, const InflowChildData&, LogicalSize childAvailable, bool isNewFc,
                                   std::optional<LayoutUnit> forcedBfcBlockOffset, bool hasClearancePast) const;
  PreviousInflowPosition computeInflowPosition(const PreviousInflowPosition&, const LayoutBox&, const InflowChildData&,
                                               LayoutUnit childLogicalBlockOffset, const LayoutResult&,
                                               bool selfCollapsingChildHadClearance) const;
  void propagateBaselineFromBlockChild(const LayoutBox&, const PhysicalBoxFragment&, LayoutUnit blockOffset);
  void addChildResult(LayoutBox&, const LayoutResult&, LogicalOffset, const BoxStrut& margins);

  // Outside markers (CSS Lists 3 §3.5).
  RefPtr<const LayoutResult> layoutMarker(LayoutBox&) const;
  LayoutUnit markerInlineOffset(const LayoutBox&, LayoutUnit markerInlineSize) const;
  LayoutUnit markerAscent(const LayoutResult&) const;
  LayoutUnit markerFloatOffset(LayoutUnit blockOffset) const;
  void addMarker(LayoutBox&, const LayoutResult&, LayoutUnit blockOffset);
  bool positionListMarkerAtChild(const LayoutResult&, LayoutUnit& contentBlockOffset, PreviousInflowPosition&);
  bool positionListMarkerWithoutLineBoxes(PreviousInflowPosition&);

  // text-box-trim (CSS Inline 3 §6.3).
  LayoutUnit centralBaselineOffset() const;
  LayoutUnit firstLineTrim(InlineNode) const;
  LayoutUnit lastLineTrim(const InlineLineResult&) const;

  // The end.
  LayoutUnit defaultBlockSize() const;
  LayoutUnit clampIntrinsicBlockSize(const MarginStrut& endStrut) const;
  RefPtr<const LayoutResult> finishLayout(PreviousInflowPosition&);

  BlockNode node_;
  LayoutBox* box_;
  const ConstraintSpace& space_;
  const style::ComputedStyle& style_;
  WritingDirectionMode wd_;
  BoxFragmentBuilder builder_;
  ExclusionSpace exclusion_;
  BoxStrut borders_, padding_, bp_, bsp_;
  LayoutUnit inlineSize_;
  LogicalSize childAvailable_, childPercent_;
  LayoutUnit replacedChildPercentBlock_;
  LayoutUnit intrinsicBlockSize_;
  bool abortWhenBfcBlockOffsetUpdated_ = false;
  bool placedInflowContent_ = false;
  LogicalRect lastChildRect_;
  // Line in progress, for the client calls that do not say.
  LayoutUnit currentLineTop_, currentLineBlockSize_;
  size_t exclusionCountAtQuery_ = 0;
  bool floatPlacedOnLine_ = false, inlineHasFloats_ = false, inlineHasBlocks_ = false;
  // line-clamp: lines left to show; at 0 the rest is hidden and this box ends where the last one shown did.
  bool isPastLineClamp() const { return linesUntilClamp_ && *linesUntilClamp_ <= 0; }
  std::optional<int> linesUntilClamp_;
  std::optional<LayoutUnit> clampBlockEnd_;
  bool lineClampBox_ = false;
  bool trimStart_ = false, trimEnd_ = false;
  LayoutBox* lastInflowChild_ = nullptr;
  LayoutBox* unpositionedMarker_ = nullptr;
  LayoutUnit firstLinePush_;
  std::optional<LayoutUnit> firstLinePushNeeded_;
};

}  // namespace web::layout
