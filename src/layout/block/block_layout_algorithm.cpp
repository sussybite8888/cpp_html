// Block flow (CSS 2.1 §8.3.1 margin collapsing, §9.5 floats, §9.5.2 clearance, §10 sizes; docs/design/layout.md §9).
// See the header for the protocol. Deliberate deviations from the plain spec, all Chrome's:
//   * A self-collapsing child of a box whose BFC offset is unknown sits at offset 0 of that box, not where CSS 2.1 §8.3.1
//     would put it if its parent's margin ended up elsewhere (Blink's CalculateLogicalOffset).
//   * A self-collapsing child in a box that knows its BFC offset is after all the margins that collapsed through it, those of
//     its descendants too but not its own end margin, and what floats in it goes by that as well. CSS 2.1 §8.3.1 would have
//     it at the position it would have with a non-zero bottom border.
//   * An outside marker counts for the block size of its list item when it has no line to sit on (csswg-drafts#2418).
// Owned by layout-block-sizing (replaces the wave-0 stack of children).
#include "layout/block/block_layout_algorithm.h"

#include <algorithm>

#include "dom/document.h"
#include "layout/exclusions/shape_outside.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/inline/lines/logical_line_builder.h"
#include "layout/layout_algorithm.h"
#include "layout/length_utils.h"
#include "style/types/box.h"

namespace web::layout {

namespace {

// The logical sides of a margin in the container's writing mode, for the quirk bit (Blink's HasMarginBlockStartQuirk).
const style::Length& marginBlockStartLength(const style::ComputedStyle& s, WritingDirectionMode wd) {
  if (wd.isHorizontal()) return s.marginTop();
  return wd.isFlippedBlocks() ? s.marginRight() : s.marginLeft();
}

const style::Length& marginBlockEndLength(const style::ComputedStyle& s, WritingDirectionMode wd) {
  if (wd.isHorizontal()) return s.marginBottom();
  return wd.isFlippedBlocks() ? s.marginLeft() : s.marginRight();
}

bool isMarginAuto(const style::ComputedStyle& s, WritingDirectionMode wd, bool start) {
  if (wd.isHorizontal()) return (start == wd.isLtr() ? s.marginLeft() : s.marginRight()).isAuto();
  return (start != wd.isInlineReversedPhysically() ? s.marginTop() : s.marginBottom()).isAuto();
}

bool hasClearance(const style::ComputedStyle& s) { return s.clear() != style::EClear::None; }

bool hasPercentOrStretch(const style::Length& l) {
  return l.hasPercent() || l.type() == style::Length::Type::Stretch;
}

// CSS Overflow 4 §5: lines left before the clamp point, from an ancestor or this box (`-webkit-line-clamp`).
std::optional<int> lineClampFor(const LayoutBox& box, const ConstraintSpace& space) {
  if (space.lineClampCount()) return space.lineClampCount();
  const style::ComputedStyle& s = box.style();
  if (s.lineClamp() <= 0 || s.boxOrient() != style::EBoxOrient::Vertical) return std::nullopt;
  if (s.display() != style::EDisplay::WebkitBox && s.display() != style::EDisplay::WebkitInlineBox) return std::nullopt;
  return s.lineClamp();
}

style::EClear physicalClear(style::EClear c, TextDirection direction) {
  if (c == style::EClear::InlineStart) return direction == TextDirection::Ltr ? style::EClear::Left : style::EClear::Right;
  if (c == style::EClear::InlineEnd) return direction == TextDirection::Ltr ? style::EClear::Right : style::EClear::Left;
  return c;
}

}  // namespace

BlockLayoutAlgorithm::BlockLayoutAlgorithm(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken*,
                                           LayoutUnit firstLinePush)
    : node_(node), box_(node.box()), space_(space), style_(node.style()), wd_(space.writingDirection()),
      builder_(node, space, space.writingDirection()), exclusion_(space.exclusionSpace()), firstLinePush_(firstLinePush) {
  borders_ = computeBorders(space_, node_);
  padding_ = computePadding(space_, style_);
  bp_ = borders_ + padding_;
  bsp_ = bp_ + computeScrollbars(space_, node_);
  builder_.setBorders(borders_);
  builder_.setPadding(padding_);
  builder_.setScrollbars(computeScrollbars(space_, node_));
  inlineSize_ = computeInlineSizeForFragment(space_, node_, bp_);
  builder_.setInlineSize(inlineSize_);
  builder_.setBfcLineOffset(space_.bfcOffset().lineOffset);
  builder_.addAdjoiningObjectTypes(space_.adjoiningObjectTypes());
  if (space_.hasFloats()) builder_.setHasClearanceOrFloatDependency();

  // CSS 2.1 §10.2: what children resolve percentages against; a box of indefinite block size gives them indefinite,
  // unless the HTML percentage height quirk passes through. Anonymous boxes are transparent to it.
  const LayoutUnit defaultSize = defaultBlockSize();
  const LayoutUnit initialBlockSize = space_.isInitialBlockSizeIndefinite()
                                          ? kIndefiniteSize
                                          : computeBlockSizeForFragment(space_, node_, bp_, defaultSize, inlineSize_);
  childAvailable_.inlineSize = (inlineSize_ - bsp_.inlineSum()).clampNegativeToZero();
  childAvailable_.blockSize =
      initialBlockSize == kIndefiniteSize ? kIndefiniteSize : (initialBlockSize - bsp_.blockSum()).clampNegativeToZero();
  childPercent_ = childAvailable_;
  replacedChildPercentBlock_ = childAvailable_.blockSize;
  if (space_.isAnonymous() || box_->isAnonymousBox()) {
    childAvailable_.blockSize = space_.availableSize().blockSize;
    childPercent_.blockSize = space_.percentageResolutionSize().blockSize;
    replacedChildPercentBlock_ = space_.replacedPercentageResolutionBlockSize();
  } else if (childPercent_.blockSize == kIndefiniteSize && !space_.isTableCell() &&
             usesParentPercentageResolutionBlockSizeForChildren(*box_)) {
    childPercent_.blockSize = space_.percentageResolutionSize().blockSize;
    replacedChildPercentBlock_ = space_.replacedPercentageResolutionBlockSize();
  }
  intrinsicBlockSize_ = bsp_.blockStart;
  linesUntilClamp_ = lineClampFor(*box_, space_);
  lineClampBox_ = linesUntilClamp_.has_value() && !space_.lineClampCount();
  // CSS Inline 3 §6.3: the first and last formatted lines of what the box has, as long as nothing is between it and them: as
  // measured, border or padding of a block on the way stops it, and it goes on into a block container that is a formatting
  // context root but not into a flex container or a table.
  trimStart_ = (space_.shouldTextBoxTrimStart() && bp_.blockStart == LayoutUnit()) ||
               style_.textBoxTrim() == style::ETextBoxTrim::TrimStart || style_.textBoxTrim() == style::ETextBoxTrim::TrimBoth;
  trimEnd_ = (space_.shouldTextBoxTrimEnd() && bp_.blockEnd == LayoutUnit()) ||
             style_.textBoxTrim() == style::ETextBoxTrim::TrimEnd || style_.textBoxTrim() == style::ETextBoxTrim::TrimBoth;
}

// --- BFC offset ------------------------------------------------------------------------------------------------------

bool BlockLayoutAlgorithm::resolveBfcBlockOffset(PreviousInflowPosition& p, LayoutUnit offset,
                                                 std::optional<LayoutUnit> forced) {
  if (isBfcResolved()) return true;
  offset = forced.value_or(offset);
  // CSS 2.1 §9.5.2: clearance decides when it reaches further than the collapsed margins.
  if (space_.hasClearanceOffset() && offset < space_.clearanceOffset()) {
    offset = space_.clearanceOffset();
    builder_.setIsPushedByFloats();
  }
  builder_.setBfcBlockOffset(offset);
  if (abortWhenBfcBlockOffsetUpdated_ && offset != space_.expectedBfcBlockOffset() && !space_.bfcAbortForbidden()) return false;
  // Something solid: the margins pending are behind us. Children start after border and padding. What collapsed through
  // has its position now.
  builder_.resetAdjoiningObjectTypes();
  p.logicalBlockOffset = bsp_.blockStart;
  p.marginStrut = MarginStrut();
  return true;
}

LogicalOffset BlockLayoutAlgorithm::logicalFromBfc(BfcOffset offset, LayoutUnit childInlineSize) const {
  const LayoutUnit relative = offset.lineOffset - space_.bfcOffset().lineOffset;
  return {wd_.isLtr() ? relative : inlineSize_ - relative - childInlineSize, offset.blockOffset - fragmentBfcBlockOffset()};
}

RefPtr<const LayoutResult> BlockLayoutAlgorithm::layout() {
  PreviousInflowPosition previous{LayoutUnit(), space_.marginStrut(), false};
  // CSS 2.1 §8.3.1: a parent's margin does not collapse with its first child's when border or padding separates them,
  // or when the parent establishes a new formatting context. Then the position is known right away.
  if (bp_.blockStart != LayoutUnit() || space_.isNewFormattingContext() || bsp_.blockStart != LayoutUnit()) {
    const bool discard = previous.marginStrut.discardMargins && bsp_.blockStart == LayoutUnit();
    if (!resolveBfcBlockOffset(previous)) return builder_.abort(LayoutResult::Status::BfcBlockOffsetResolved);
    previous.logicalBlockOffset = bsp_.blockStart;
    if (discard) previous.marginStrut.discardMargins = true;
  }
  // HTML quirks "margin collapsing": <body> and table cells ignore quirky margins at their start.
  if (isQuirkyContainer(*box_)) previous.marginStrut.isQuirkyContainerStart = true;
  // CSS Contain 2 §4.1.1 content-visibility: hidden skips the contents; they get no fragments.
  if (style_.contentVisibility() != style::EContentVisibility::Hidden) {
    if (layoutChildren(previous) != Status::Success) return builder_.abort(LayoutResult::Status::BfcBlockOffsetResolved);
  }
  return finishLayout(previous);
}

BlockLayoutAlgorithm::Status BlockLayoutAlgorithm::layoutChildren(PreviousInflowPosition& previous) {
  if (trimEnd_) {
    for (LayoutObject* c = box_->lastChild(); c; c = c->previousSibling()) {
      if (c->isFloating() || c->isOutOfFlowPositioned() || !c->isBox()) continue;
      lastInflowChild_ = static_cast<LayoutBox*>(c);
      break;
    }
  }
  if (box_->hasInlineChildren()) {
    if (box_->firstChild() && box_->firstChild()->isListMarker()) unpositionedMarker_ = static_cast<LayoutBox*>(box_->firstChild());
    return handleInlineChildren(InlineNode(box_), previous);
  }
  for (LayoutObject* c = box_->firstChild(); c;) {
    if (c->isListMarker()) {
      // Placed against the first line or baseline found (CSS Lists 3 §3.5).
      unpositionedMarker_ = static_cast<LayoutBox*>(c);
      c = c->nextSibling();
      continue;
    }
    if (c->isOutOfFlowPositioned()) {
      handleOutOfFlow(*static_cast<LayoutBox*>(c), previous);
      c = c->nextSibling();
      continue;
    }
    if (c->isFloating()) {
      handleFloat(*static_cast<LayoutBox*>(c), previous);
      c = c->nextSibling();
      continue;
    }
    if (c->isInlineLevel() || !c->isBox()) {
      // Inline-level children next to blocks: the tree builder wraps them, unless the box is not one it normalizes.
      LayoutObject* end = c;
      while (end && (end->isInlineLevel() || !end->isBox() || end->isFloating() ||
                     (end->isOutOfFlowPositioned() && !end->isListMarker()))) {
        end = end->nextSibling();
      }
      if (handleInlineChildren(InlineNode(box_, c, end), previous) != Status::Success) return Status::Abort;
      c = end;
      continue;
    }
    auto* child = static_cast<LayoutBox*>(c);
    c = c->nextSibling();
    if (handleBlockChild(*child, previous) != Status::Success) return Status::Abort;
  }
  return Status::Success;
}

BlockLayoutAlgorithm::Status BlockLayoutAlgorithm::handleBlockChild(LayoutBox& child, PreviousInflowPosition& previous) {
  // CSS Overflow 4 §5, as measured: when something comes after the last line shown (a block here, a line or a block in a
  // child below), this box ends where the line or block with that last line ended, without its margins. Without anything
  // after it nothing is clamped.
  if (isPastLineClamp() && !clampBlockEnd_) clampBlockEnd_ = previous.logicalBlockOffset;
  bool newFc = establishesNewFormattingContextAfterPropagation(child) || child.style().writingMode() != wd_.mode;
  // The children of a line-clamped -webkit-box are in a block flow, even though the box is a flex container to the tree.
  if (newFc && lineClampBox_ && !child.isScrollContainer() && !child.isReplaced() && child.style().writingMode() == wd_.mode &&
      child.formattingContextKind() == FormattingContextKind::Block && child.style().display() != style::EDisplay::FlowRoot &&
      !style::containFlags(child.style()).layout && !style::containFlags(child.style()).paint) {
    newFc = false;
  }
  return newFc ? handleNewFormattingContext(child, previous) : handleInflow(child, previous);
}

// --- In-flow children ------------------------------------------------------------------------------------------------

BoxStrut BlockLayoutAlgorithm::calculateMargins(LayoutBox& child, bool isNewFc) const {
  const style::ComputedStyle& s = child.style();
  BoxStrut margins = computeMarginsInContainer(s, childPercent_.inlineSize.clampIndefiniteToZero(), wd_);
  if (isNewFc) return margins;
  // CSS 2.1 §10.3.3: the BFC line offset of a child needs its size when auto margins, the -webkit- alignments or an RTL
  // parent (line-left is the far side) make it depend on it.
  const style::ETextAlign align = style_.textAlign();
  const bool webkitAlign = align == style::ETextAlign::WebkitLeft || align == style::ETextAlign::WebkitRight ||
                           align == style::ETextAlign::WebkitCenter;
  if (!isMarginAuto(s, wd_, true) && !isMarginAuto(s, wd_, false) && !webkitAlign && wd_.isLtr()) return margins;
  ConstraintSpaceBuilder b(space_, WritingDirectionMode(s.writingDirection()), false);
  b.setAvailableSize(childAvailable_);
  b.setPercentageResolutionSize(childPercent_);
  b.setInlineAutoBehavior(AutoSizeBehavior::StretchImplicit);
  const ConstraintSpace childSpace = b.toConstraintSpace();
  const BlockNode node(&child);
  const BoxStrut childBp = computeBorders(childSpace, node) + computePadding(childSpace, s);
  resolveInlineAutoMargins(s, style_, wd_, childAvailable_.inlineSize,
                           computeInlineSizeForFragment(childSpace, node, childBp), margins);
  return margins;
}

BlockLayoutAlgorithm::InflowChildData BlockLayoutAlgorithm::computeChildData(const PreviousInflowPosition& previous,
                                                                             LayoutBox& child, bool isNewFc) {
  BoxStrut margins = calculateMargins(child, isNewFc);
  // CSS Box 4 §3.2 margin-trim: block-start margins at the container's start edge go.
  if (!placedInflowContent_ && (style_.marginTrim() & style::MarginTrim::kBlockStart)) margins.blockStart = LayoutUnit();
  MarginStrut strut = previous.marginStrut;
  strut.append(margins.blockStart, marginBlockStartLength(child.style(), wd_).isQuirky());
  const BfcOffset estimate{contentLineLeft() + margins.lineLeft(wd_.direction),
                           bfcBlockOffset() + previous.logicalBlockOffset};
  return {estimate, strut, margins};
}

ConstraintSpace BlockLayoutAlgorithm::createChildSpace(LayoutBox& child, const InflowChildData& data,
                                                       LogicalSize childAvailable, bool isNewFc,
                                                       std::optional<LayoutUnit> forced, bool hasClearancePast) const {
  const style::ComputedStyle& s = child.style();
  // CSS Writing Modes 4 §8: the root takes its used writing mode and direction from <body>, as the viewport does.
  const WritingDirectionMode own = box_->isView() && child.isDocumentElement() ? wd_ : WritingDirectionMode(s.writingDirection());
  ConstraintSpaceBuilder b(space_, own, isNewFc);
  if (own.isHorizontal() != wd_.isHorizontal()) {
    b.setOrthogonalFallbackInlineSize(orthogonalFallbackInlineSize(style_, child));
  } else if (!autoInlineSizeShouldFitContent(child) && child.formattingContextKind() != FormattingContextKind::Table) {
    b.setInlineAutoBehavior(AutoSizeBehavior::StretchImplicit);
  }
  b.setAvailableSize(childAvailable);
  b.setPercentageResolutionSize(childPercent_);
  b.setReplacedPercentageResolutionBlockSize(replacedChildPercentBlock_);
  const bool hasBfc = isBfcResolved();
  b.setBaselineAlgorithmType(space_.baselineAlgorithmType());
  // CSS Overflow 4 §5: what comes after the last line shown goes on in the flow, and is not painted.
  if (space_.isHiddenForPaint() || isPastLineClamp()) b.setIsHiddenForPaint(true);
  if (child.formattingContextKind() == FormattingContextKind::Block)
    b.setShouldTextBoxTrim(trimStart_, trimEnd_ && lastInflowChild_ == &child);
  if (isNewFc) {
    b.setStretchIgnoresBlockMargins(!space_.isNewFormattingContext() && bsp_.blockStart == LayoutUnit(),
                                    !space_.isNewFormattingContext() && bsp_.blockEnd == LayoutUnit());
  }
  if (!isNewFc) {
    // Propagate a forced offset to the first children until something solid takes it.
    if (!hasBfc && space_.forcedBfcBlockOffset()) b.setForcedBfcBlockOffset(space_.forcedBfcBlockOffset());
    if (forced) b.setForcedBfcBlockOffset(forced);
    b.setBfcOffset(data.bfcOffsetEstimate);
    b.setMarginStrut(data.marginStrut);
    b.setExclusionSpace(exclusion_);
    if (!hasBfc) b.setAdjoiningObjectTypes(builder_.adjoiningObjectTypes());
    b.setAncestorHasClearancePastAdjoiningFloats(hasClearancePast || space_.ancestorHasClearancePastAdjoiningFloats());
    LayoutUnit clearance = space_.isNewFormattingContext() ? LayoutUnit::min() : space_.clearanceOffset();
    clearance = gfx::layoutMax(clearance, exclusion_.clearanceOffset(resolvedClear(s, wd_.direction)));
    b.setClearanceOffset(clearance);
    b.setAllowsBfcAbort(true);
    // As measured, a block past the clamp point has the block size of its first line, with the others in its overflow.
    if (linesUntilClamp_) b.setLineClampCount(std::max(*linesUntilClamp_, 1));
    b.setStretchIgnoresBlockMargins(!space_.isNewFormattingContext() && bsp_.blockStart == LayoutUnit(),
                                    !space_.isNewFormattingContext() && bsp_.blockEnd == LayoutUnit());
  }
  return b.toConstraintSpace();
}

bool BlockLayoutAlgorithm::hasClearancePastAdjoiningFloats(uint8_t adjoining, const style::ComputedStyle& child) const {
  if (!(adjoining & kAdjoiningFloatBoth)) return false;
  switch (resolvedClear(child, wd_.direction)) {
    case style::EClear::Both: return true;
    case style::EClear::Left: return adjoining & kAdjoiningFloatLeft;
    case style::EClear::Right: return adjoining & kAdjoiningFloatRight;
    default: return false;
  }
}

BlockLayoutAlgorithm::Status BlockLayoutAlgorithm::handleInflow(LayoutBox& child, PreviousInflowPosition& previous) {
  const bool clearancePast = !isBfcResolved() && hasClearancePastAdjoiningFloats(builder_.adjoiningObjectTypes(), child.style());
  std::optional<LayoutUnit> forced;
  // A child that clears the floats adjoining us separates them from what follows: we know where we are, and where it is.
  if (clearancePast) {
    if (!resolveBfcBlockOffset(previous)) return Status::Abort;
    forced = exclusion_.clearanceOffset(resolvedClear(child.style(), wd_.direction));
  }
  InflowChildData data = computeChildData(previous, child, false);
  const ConstraintSpace childSpace = createChildSpace(child, data, childAvailable_, false, forced, clearancePast);
  RefPtr<const LayoutResult> result = BlockNode(&child).layout(childSpace);
  return finishInflow(child, childSpace, clearancePast, std::move(result), data, previous);
}

BlockLayoutAlgorithm::Status BlockLayoutAlgorithm::finishInflow(LayoutBox& child, const ConstraintSpace& childSpace,
                                                                bool clearancePast, RefPtr<const LayoutResult> result,
                                                                InflowChildData& data, PreviousInflowPosition& previous) {
  std::optional<LayoutUnit> childBfc = result->bfcBlockOffset();
  const bool aborted = result->status() == LayoutResult::Status::BfcBlockOffsetResolved;
  // An aborted child got far enough to know a position: it does not collapse through.
  const bool isSelfCollapsing = !aborted && result->isSelfCollapsing();
  const bool normalChildHadClearance = !isSelfCollapsing && result->isPushedByFloats();

  // A self-collapsing child that we collapsed through, so its clearance has to be found here: when the border edge it
  // would have without its own margins is above the floats it clears (CSS 2.1 §9.5.2). As measured, Chrome also counts it
  // as cleared when the floats reach further below this box's own start than the margins the child collapsed with,
  // wherever the content above has got to: that is how a clearfix (`.cf::after{display:block;clear:both}` with a taller
  // float) holds the end margin of its last child. Either way it stays where the margins put it unless that is above the
  // floats, and those margins are separated from what comes after. A position it was told counts as where the margins put it.
  bool selfCollapsingChildHadClearance = isSelfCollapsing && clearancePast;
  if (isSelfCollapsing && !clearancePast && childSpace.hasClearanceOffset() && hasClearance(child.style())) {
    const LayoutUnit clearance = childSpace.clearanceOffset();
    const LayoutUnit collapsed = result->endMarginStrut().sum();
    if (childBfc ? *childBfc < clearance : clearance - bfcBlockOffset() > collapsed) {
      selfCollapsingChildHadClearance = true;
      childBfc = gfx::layoutMax(clearance, childBfc.value_or(data.bfcOffsetEstimate.blockOffset + collapsed));
    }
  }
  if (selfCollapsingChildHadClearance) {
    // The margins so far are in front of it: they decide where we are.
    if (!resolveBfcBlockOffset(previous)) return Status::Abort;
    MarginStrut own;
    own.append(data.margins.blockStart, marginBlockStartLength(child.style(), wd_).isQuirky());
    data.marginStrut = own;
  }

  // The child has found a position in the BFC, so we have one: its start margin collapsed with ours, unless clearance
  // came between. Floats placed so far went by the expected offset: if that was wrong we abort too.
  if (!isSelfCollapsing && childBfc && !isBfcResolved()) {
    if (aborted) abortWhenBfcBlockOffsetUpdated_ = true;
    LayoutUnit offset = *childBfc;
    if (normalChildHadClearance) {
      if (space_.clearanceOffset() == childSpace.clearanceOffset()) builder_.setIsPushedByFloats();
      else offset = space_.forcedBfcBlockOffset().value_or(nextBorderEdge(previous));  // what it was told still goes
    }
    if (!resolveBfcBlockOffset(previous, offset, std::nullopt)) return Status::Abort;
  }

  // Once more when the child aborted, was cleared, or has floats placed by an expectation while we know better now.
  bool relayout = aborted || selfCollapsingChildHadClearance;
  if (isBfcResolved() && !childBfc && isSelfCollapsing && result->adjoiningObjectTypes()) {
    childBfc = data.bfcOffsetEstimate.blockOffset + result->endMarginStrut().sum();
    relayout = true;
  }
  if (relayout) {
    ConstraintSpace newSpace = createChildSpace(child, data, childAvailable_, false, childBfc, clearancePast);
    result = BlockNode(&child).layout(newSpace);
    // Even a second pass can abort: a block further down did not fit next to the floats where it was going to be, and
    // that moved everything. One more with that offset; after that a result is a result.
    if (result->status() == LayoutResult::Status::BfcBlockOffsetResolved) {
      childBfc = result->bfcBlockOffset();
      newSpace = createChildSpace(child, data, childAvailable_, false, childBfc, clearancePast).withoutBfcAbort();
      result = BlockNode(&child).layout(newSpace);
    }
    if (result->bfcBlockOffset()) childBfc = result->bfcBlockOffset();
  }

  exclusion_ = result->exclusionSpace();
  const PhysicalBoxFragment& fragment = result->fragment();
  const LogicalSize childSize = toLogicalSize(fragment.size(), wd_.mode);
  const bool finalSelfCollapsing = result->isSelfCollapsing();
  if (!isBfcResolved() && result->adjoiningObjectTypes()) {
    builder_.addAdjoiningObjectTypes(result->adjoiningObjectTypes());
    if (!space_.forcedBfcBlockOffset()) abortWhenBfcBlockOffsetUpdated_ = true;
  }

  // Where the fragment goes. A self-collapsing child that knows no position is past the margins that collapsed through it,
  // those inside it too but not its own end margin (as measured: the same strut that places its floats above). With our own
  // position still unknown it goes at our start, as Blink does.
  LayoutUnit blockOffset;
  if (childBfc && isBfcResolved()) blockOffset = *childBfc - *builder_.bfcBlockOffset();
  else if (isBfcResolved()) {
    blockOffset = previous.logicalBlockOffset + result->endMarginStrut().sum();
    // Not above the floats it or a parent clears (Blink's PositionSelfCollapsingChildWithParentBfc).
    if (childSpace.hasClearanceOffset()) blockOffset = gfx::layoutMax(blockOffset, childSpace.clearanceOffset() - *builder_.bfcBlockOffset());
  }

  if (!finalSelfCollapsing && !positionListMarkerAtChild(*result, blockOffset, previous)) return Status::Abort;
  if (!isPastLineClamp()) propagateBaselineFromBlockChild(child, fragment, blockOffset);
  const LogicalOffset offset = logicalFromBfc({data.bfcOffsetEstimate.lineOffset, LayoutUnit()}, childSize.inlineSize);
  addChildResult(child, *result, {offset.inlineOffset, blockOffset}, data.margins);
  if (result->linesUntilClamp()) linesUntilClamp_ = result->linesUntilClamp();
  if (result->endsAtLineClamp() && !clampBlockEnd_) clampBlockEnd_ = blockOffset + childSize.blockSize;
  if (!finalSelfCollapsing) placedInflowContent_ = true;
  trimStart_ = false;  // Only the first child gets it, even when that has no line (as measured).
  previous = computeInflowPosition(previous, child, data, blockOffset, *result, selfCollapsingChildHadClearance);
  return Status::Success;
}

void BlockLayoutAlgorithm::addChildResult(LayoutBox& child, const LayoutResult& result, LogicalOffset offset,
                                          const BoxStrut& margins) {
  const LogicalOffset relative = computeRelativeOffset(child.style(), wd_, childAvailable_);
  // A self-collapsing child has margins nothing separates from what is next to it: no margin box for the end padding of
  // a scroll container to come after. For the others the end margin is what collapsed through the child too (as measured).
  BoxStrut marginBox = margins;
  if (!result.isSelfCollapsing()) {
    MarginStrut end = result.endMarginStrut();
    end.append(margins.blockEnd, false);
    marginBox.blockEnd = end.sum();
  }
  builder_.addResult(result, offset + relative, result.isSelfCollapsing() ? nullptr : &marginBox, relative);
  if (result.hasDescendantThatDependsOnPercentageBlockSize()) builder_.setHasDescendantThatDependsOnPercentageBlockSize();
  lastChildRect_ = {offset, toLogicalSize(result.fragment().size(), wd_.mode)};
}

BlockLayoutAlgorithm::PreviousInflowPosition BlockLayoutAlgorithm::computeInflowPosition(
    const PreviousInflowPosition& previous, const LayoutBox& child, const InflowChildData& data, LayoutUnit blockOffset,
    const LayoutResult& result, bool selfCollapsingChildHadClearance) const {
  LayoutUnit logical;
  const bool selfCollapsing = result.isSelfCollapsing();
  if (selfCollapsing) {
    // A self-collapsing child passes through, unless clearance moved it. What follows goes on from there, with the margins
    // of the child that are still in the strut taken back: they came before the clearance (as measured).
    logical = selfCollapsingChildHadClearance ? blockOffset - result.endMarginStrut().sum() : previous.logicalBlockOffset;
  } else {
    logical = blockOffset + toLogicalSize(result.fragment().size(), wd_.mode).blockSize;
  }
  MarginStrut strut = result.endMarginStrut();
  // The end margin of a self-collapsing child inherits the quirk of its start margin (<ol style="margin-bottom:20px">).
  const style::ComputedStyle& s = child.style();
  const bool quirky = (selfCollapsing && marginBlockStartLength(s, wd_).isQuirky()) || marginBlockEndLength(s, wd_).isQuirky();
  strut.append(data.margins.blockEnd, quirky);
  // A self-collapsing sibling after the cleared one goes by the same rule: the end margins stay inside this box (Blink's
  // self_or_sibling_self_collapsing_child_had_clearance).
  return {logical, strut, selfCollapsingChildHadClearance || (previous.selfCollapsingChildHadClearance && selfCollapsing)};
}

// CSS 2.1 §10.8.1 and CSS Align 3 §9.1: first and last baselines of the block's content.
void BlockLayoutAlgorithm::propagateBaselineFromBlockChild(const LayoutBox& child, const PhysicalBoxFragment& fragment,
                                                           LayoutUnit blockOffset) {
  if (child.style().writingMode() != wd_.mode) return;
  // An inline-block looks through nothing to a table's baselines (Blink's PropagateBaselineFromBlockChild).
  if (space_.baselineAlgorithmType() == BaselineAlgorithmType::InlineBlock &&
      child.formattingContextKind() == FormattingContextKind::Table) {
    return;
  }
  std::optional<LayoutUnit> first = builder_.firstBaseline(), last = builder_.lastBaseline();
  if (!first && fragment.firstBaseline()) first = blockOffset + *fragment.firstBaseline();
  if (fragment.lastBaseline()) last = blockOffset + *fragment.lastBaseline();
  builder_.setBaselines(first, last);
}

// --- New formatting contexts (CSS 2.1 §9.4.1: "must not overlap the margin box of any floats") ------------------------

BlockLayoutAlgorithm::NewFormattingContextPlacement BlockLayoutAlgorithm::layoutNewFormattingContext(
    LayoutBox& child, const InflowChildData& data, BfcOffset origin, bool abortIfCleared) {
  const style::ComputedStyle& s = child.style();
  const LayoutUnit clearance = exclusion_.clearanceOffset(resolvedClear(s, wd_.direction));
  if (clearance > origin.blockOffset) origin.blockOffset = clearance;
  const TextDirection direction = wd_.direction;
  const LayoutUnit available = childAvailable_.inlineSize;
  NewFormattingContextPlacement placement;
  bool aborted = false;
  // Each attempt is a layout of the child. A hostile staircase of floats does not get them all.
  int attempts = 0;
  exclusion_.forEachLayoutOpportunity(origin, available, [&](const LayoutOpportunity& opportunity) {
    if (++attempts > 64 && !opportunity.isBlockSizeIndefinite()) return false;
    if (abortIfCleared && origin.blockOffset < opportunity.start.blockOffset) {
      aborted = true;
      return true;
    }
    // Which sides have floats to avoid: where the opportunity is not what the container offers.
    const bool floatsLeft = opportunity.start.lineOffset != origin.lineOffset;
    const bool floatsRight = opportunity.lineEndOffset() != origin.lineOffset + available;
    const LayoutUnit marginLeft = data.margins.lineLeft(direction), marginRight = data.margins.lineRight(direction);
    LayoutUnit lineLeft = opportunity.start.lineOffset, lineRight = opportunity.lineEndOffset();
    if (!floatsLeft && !floatsRight) {
      lineLeft += marginLeft;
      lineRight -= marginRight;
    } else {
      // Margins go under floats: only what reaches beyond them counts. Negative ones do not pull it under a float.
      lineLeft = gfx::layoutMax(lineLeft, origin.lineOffset + marginLeft.clampNegativeToZero());
      lineRight = gfx::layoutMin(lineRight, origin.lineOffset + available - marginRight.clampNegativeToZero());
    }
    const LayoutUnit size = (lineRight - lineLeft).clampNegativeToZero();
    // Sizing takes margins off the available size: they are out of the opportunity already.
    const LayoutUnit childAvailableInline = (size + data.margins.inlineSum()).clampNegativeToZero();
    const ConstraintSpace childSpace = createChildSpace(child, data, {childAvailableInline, childAvailable_.blockSize}, true,
                                                        std::nullopt, false);
    const RefPtr<const LayoutResult> result = BlockNode(&child).layout(childSpace);
    const PhysicalBoxFragment& fragment = result->fragment();
    const LogicalSize childSize = toLogicalSize(fragment.size(), wd_.mode);
    if (!opportunity.isBlockSizeIndefinite() && childSize.blockSize > opportunity.blockSize()) return false;
    if ((floatsLeft || floatsRight) && childSize.inlineSize > size) return false;
    // Auto margins are in what the opportunity leaves.
    BoxStrut margins{LayoutUnit(), LayoutUnit(), data.margins.blockStart, data.margins.blockEnd};
    resolveInlineAutoMargins(s, style_, wd_, lineRight - lineLeft, childSize.inlineSize, margins);
    placement.result = result;
    placement.bfcOffset = {lineLeft + margins.lineLeft(direction), opportunity.start.blockOffset};
    placement.margins = data.margins;
    return true;
  });
  if (aborted) placement.result = nullptr;
  return placement;
}

BlockLayoutAlgorithm::Status BlockLayoutAlgorithm::handleNewFormattingContext(LayoutBox& child,
                                                                              PreviousInflowPosition& previous) {
  const style::ComputedStyle& s = child.style();
  InflowChildData data = computeChildData(previous, child, true);
  const LayoutUnit originLine = contentLineLeft();
  // Whether the child's start margin is adjoining depends on whether it fits beside the floats where it would be with
  // it (it is akin to clearance if it does not). So: try with the margin in the strut, and if the child was pushed down,
  // again without it.
  MarginStrut adjoining = previous.marginStrut;
  adjoining.append(data.margins.blockStart, marginBlockStartLength(s, wd_).isQuirky());
  const LayoutUnit adjoiningEstimate = bfcBlockOffset() + previous.logicalBlockOffset + adjoining.sum();
  const LayoutUnit nonAdjoiningEstimate = nextBorderEdge(previous);
  LayoutUnit estimate = adjoiningEstimate;
  bool determinedBfc = false, marginSeparated = false, hadAdjoiningFloats = false;
  if (!isBfcResolved()) {
    hadAdjoiningFloats = builder_.adjoiningObjectTypes() != kAdjoiningNone;
    const bool clearancePast = space_.ancestorHasClearancePastAdjoiningFloats() ||
                               hasClearancePastAdjoiningFloats(builder_.adjoiningObjectTypes(), s);
    if (clearancePast) {
      estimate = space_.forcedBfcBlockOffset().value_or(nonAdjoiningEstimate);
      marginSeparated = true;
    } else if (space_.forcedBfcBlockOffset()) {
      // We have been here: the offset was decided, and with it whether the margin stayed in.
      estimate = *space_.forcedBfcBlockOffset();
      marginSeparated = estimate != adjoiningEstimate;
    }
    determinedBfc = true;
    if (!marginSeparated) previous.marginStrut = adjoining;
    if (!resolveBfcBlockOffset(previous, estimate, std::nullopt)) return Status::Abort;
    estimate = *builder_.bfcBlockOffset();
  } else {
    estimate = adjoiningEstimate;
  }
  const bool abortIfCleared = data.margins.blockStart != LayoutUnit() && !marginSeparated && determinedBfc;
  NewFormattingContextPlacement placement = layoutNewFormattingContext(child, data, {originLine, estimate}, abortIfCleared);
  if (!placement.result) {
    // The child went below the floats with its margin counted in, so the margin is not adjoining, and what went by it
    // (floats, the parents' position) has to do without. Floats placed already mean another pass from further up.
    if (hadAdjoiningFloats && !space_.bfcAbortForbidden()) {
      builder_.resetBfcBlockOffset();
      builder_.setBfcBlockOffset(nonAdjoiningEstimate);
      return Status::Abort;
    }
    builder_.resetBfcBlockOffset();
    if (!resolveBfcBlockOffset(previous, nonAdjoiningEstimate, std::nullopt)) return Status::Abort;
    placement = layoutNewFormattingContext(child, data, {originLine, *builder_.bfcBlockOffset()}, false);
  }
  const LayoutResult& result = *placement.result;
  const LogicalSize childSize = toLogicalSize(result.fragment().size(), wd_.mode);
  LogicalOffset offset = logicalFromBfc(placement.bfcOffset, childSize.inlineSize);
  if (!positionListMarkerAtChild(result, offset.blockOffset, previous)) return Status::Abort;
  if (!isPastLineClamp()) propagateBaselineFromBlockChild(child, result.fragment(), offset.blockOffset);
  addChildResult(child, result, offset, placement.margins);
  placedInflowContent_ = true;
  trimStart_ = false;
  previous = computeInflowPosition(previous, child, data, offset.blockOffset, result, false);
  return Status::Success;
}

// --- Out-of-flow (CSS Position 3 §4.1 static position) -----------------------------------------------------------------

void BlockLayoutAlgorithm::handleOutOfFlow(LayoutBox& child, const PreviousInflowPosition& previous) {
  LogicalOffset staticOffset{bsp_.inlineStart, previous.logicalBlockOffset};
  // The margins count only if we are known not to collapse through: otherwise this box may have no size at all.
  if (isBfcResolved()) staticOffset.blockOffset += previous.marginStrut.sum();
  if (isOriginallyInlineLevel(child)) {
    // Where a zero-size line would have gone, which floats decide (and a relayout when they turn out elsewhere).
    if (!isBfcResolved()) {
      builder_.addAdjoiningObjectTypes(kAdjoiningInlineOutOfFlow);
      if (!space_.forcedBfcBlockOffset()) abortWhenBfcBlockOffsetUpdated_ = true;
    }
    const BfcOffset origin{contentLineLeft(), fragmentBfcBlockOffset() + staticOffset.blockOffset};
    const LayoutOpportunity opportunity = exclusion_.findLayoutOpportunity(origin, childAvailable_.inlineSize, LayoutUnit());
    const bool ltr = wd_.isLtr();
    const LayoutUnit relative = (ltr ? opportunity.start.lineOffset : opportunity.lineEndOffset()) - origin.lineOffset;
    LayoutUnit inlineOffset = ltr ? relative : childAvailable_.inlineSize - relative;
    const LayoutUnit lineOffset = inlineOffsetForTextAlign(style_, opportunity.inlineSize);
    inlineOffset += ltr ? lineOffset : opportunity.inlineSize - lineOffset;
    inlineOffset += resolveLengthOrZero(style_.textIndent().length, childAvailable_.inlineSize);
    staticOffset.inlineOffset += inlineOffset;
  }
  builder_.addOutOfFlowChildCandidate(BlockNode(&child), staticOffset);
}

// --- Floats (CSS 2.1 §9.5.1) ---------------------------------------------------------------------------------------------

ConstraintSpace BlockLayoutAlgorithm::floatSpace(LayoutBox& child) const {
  ConstraintSpaceBuilder b(space_, WritingDirectionMode(child.style().writingDirection()), true);
  if (child.style().isHorizontalWritingMode() != wd_.isHorizontal())
    b.setOrthogonalFallbackInlineSize(orthogonalFallbackInlineSize(style_, child));
  b.setAvailableSize(childAvailable_);
  b.setPercentageResolutionSize(childPercent_);
  b.setReplacedPercentageResolutionBlockSize(replacedChildPercentBlock_);
  b.setIsPaintedAtomically(true);
  return b.toConstraintSpace();
}

LayoutUnit BlockLayoutAlgorithm::floatInlineSize(LayoutBox& child) {
  const ConstraintSpace childSpace = floatSpace(child);
  const RefPtr<const LayoutResult> result = BlockNode(&child).layout(childSpace);
  const BoxStrut margins = computeMarginsInContainer(child.style(), childPercent_.inlineSize.clampIndefiniteToZero(), wd_);
  return (toLogicalSize(result->fragment().size(), wd_.mode).inlineSize + margins.inlineSum()).clampNegativeToZero();
}

void BlockLayoutAlgorithm::placeFloat(LayoutBox& child, BfcOffset origin) {
  const ConstraintSpace childSpace = floatSpace(child);
  const RefPtr<const LayoutResult> result = BlockNode(&child).layout(childSpace);
  const PhysicalBoxFragment& fragment = result->fragment();
  const LogicalSize size = toLogicalSize(fragment.size(), wd_.mode);
  const style::ComputedStyle& s = child.style();
  const LayoutUnit percentBase = childPercent_.inlineSize.clampIndefiniteToZero();
  const BoxStrut margins = computeMarginsInContainer(s, percentBase, wd_);
  // Rule 5: not above an earlier float's top; §9.5.2: below what it clears. Rules 1-4, 6-8 by the first opportunity with
  // room for its margin box, on the side it floats to.
  origin.blockOffset = gfx::layoutMax(origin.blockOffset, exclusion_.lastFloatBlockStart());
  origin.blockOffset = gfx::layoutMax(origin.blockOffset, exclusion_.clearanceOffset(resolvedClear(s, wd_.direction)));
  const LayoutUnit marginBoxInline = size.inlineSize + margins.inlineSum();
  const LayoutUnit marginBoxBlock = size.blockSize + margins.blockSum();
  const LayoutOpportunity opportunity =
      exclusion_.findLayoutOpportunity(origin, childAvailable_.inlineSize, marginBoxInline);
  const bool isLeft = resolvedFloat(s, wd_.direction) != style::EFloat::Right;
  ExclusionArea area;
  area.type = isLeft ? style::EFloat::Left : style::EFloat::Right;
  area.rect.start.lineOffset = isLeft ? opportunity.start.lineOffset : opportunity.lineEndOffset() - marginBoxInline;
  area.rect.start.blockOffset = opportunity.start.blockOffset;
  area.rect.end.lineOffset = area.rect.start.lineOffset + marginBoxInline.clampNegativeToZero();
  area.rect.end.blockOffset = area.rect.start.blockOffset + marginBoxBlock.clampNegativeToZero();
  const BfcOffset bfc{area.rect.start.lineOffset + margins.lineLeft(wd_.direction),
                      area.rect.start.blockOffset + margins.blockStart};
  area.shape = createShapeExclusion(child, fragment.size(), bfc, wd_, percentBase);
  exclusion_.add(area);
  const LogicalOffset offset = logicalFromBfc(bfc, size.inlineSize);
  const LogicalOffset relative = computeRelativeOffset(s, wd_, childAvailable_);
  // Its margin box counts for the end padding of a scroll container, like that of in-flow content (as measured).
  builder_.addResult(*result, offset + relative, &margins, relative);
  // A float does not make the parent's percentages matter unless it depends on them itself.
  if (result->hasDescendantThatDependsOnPercentageBlockSize()) builder_.setHasDescendantThatDependsOnPercentageBlockSize();
}

void BlockLayoutAlgorithm::handleFloat(LayoutBox& child, const PreviousInflowPosition& previous) {
  // Without a position in the BFC a float goes by the expected one; if that turns out wrong: another pass.
  const LayoutUnit origin = isBfcResolved() ? nextBorderEdge(previous) : space_.expectedBfcBlockOffset();
  if (!isBfcResolved()) {
    builder_.addAdjoiningObjectTypes(resolvedFloat(child.style(), wd_.direction) == style::EFloat::Right ? kAdjoiningFloatRight
                                                                                                        : kAdjoiningFloatLeft);
    if (!space_.forcedBfcBlockOffset()) abortWhenBfcBlockOffsetUpdated_ = true;
  }
  placeFloat(child, {contentLineLeft(), origin});
}

// --- Inline children -------------------------------------------------------------------------------------------------

static constexpr size_t kMaxLineBands = 256;

std::vector<LineOpportunityBand> BlockLayoutAlgorithm::lineOpportunities(LayoutUnit blockOffset, LayoutUnit available) {
  std::vector<LineOpportunityBand> bands;
  exclusionCountAtQuery_ = exclusion_.areas().size();
  if (!exclusion_.hasFloats() && !inlineHasFloats_) return bands;
  const LayoutUnit left = contentLineLeft(), fragmentBfc = fragmentBfcBlockOffset();
  exclusion_.forEachLayoutOpportunity({left, fragmentBfc + blockOffset}, available, [&](const LayoutOpportunity& o) {
    const LayoutUnit lineLeft = o.start.lineOffset - left, lineRight = o.lineEndOffset() - left;
    LineOpportunityBand band;
    band.edges = {lineLeft, lineRight, lineLeft, lineRight};
    band.blockStart = o.start.blockOffset - fragmentBfc;
    band.blockEnd = o.isBlockSizeIndefinite() ? LayoutUnit::max() : o.blockEndOffset - fragmentBfc;
    bands.push_back(band);
    return bands.size() >= kMaxLineBands;
  });
  // A hostile staircase of floats has a number of rectangles quadratic in them, and each line asks. Past the nearest ones
  // only what is below all floats is left, which is enough to go on.
  if (bands.size() >= kMaxLineBands && bands.back().blockEnd != LayoutUnit::max()) {
    const LayoutOpportunity last = exclusion_.lastLayoutOpportunity({left, fragmentBfc + blockOffset}, available);
    LineOpportunityBand band;
    band.edges = {last.start.lineOffset - left, last.lineEndOffset() - left, last.start.lineOffset - left, last.lineEndOffset() - left};
    band.blockStart = last.start.blockOffset - fragmentBfc;
    bands.push_back(band);
  }
  // The layouter only looks again at a line (and at what lineOpportunityIn says now) while it has another band to go to.
  if (inlineHasFloats_ && bands.size() == 1) bands.push_back(bands.back());
  return bands;
}

// A float placed on the line since the bands were made has changed the line's edges (CSS 2.1 §9.5.1): the line is broken
// again with what is free at its top now.
LineLayoutOpportunity BlockLayoutAlgorithm::lineOpportunityIn(const LineOpportunityBand& band, LayoutUnit lineBlockSize,
                                                              LayoutUnit blockDelta) {
  currentLineTop_ = band.blockStart + blockDelta;
  currentLineBlockSize_ = lineBlockSize;
  const LayoutUnit left = contentLineLeft(), fragmentBfc = fragmentBfcBlockOffset();
  const LayoutUnit top = fragmentBfc + currentLineTop_;
  LineLayoutOpportunity edges = band.edges;
  if (exclusion_.areas().size() != exclusionCountAtQuery_) {
    const LayoutOpportunity o = exclusion_.findLayoutOpportunity({left, top}, childAvailable_.inlineSize, LayoutUnit());
    // No room at this offset at all (a float as wide as everything): a line of no width, which moves the line down.
    edges = o.start.blockOffset == top
                ? LineLayoutOpportunity{o.start.lineOffset - left, o.lineEndOffset() - left, o.start.lineOffset - left, o.lineEndOffset() - left}
                : LineLayoutOpportunity{};
  }
  if (!exclusion_.hasShapes()) return edges;
  LayoutOpportunity rect;
  rect.start = {left + edges.floatLineLeftOffset, top};
  rect.inlineSize = edges.availableFloatInlineSize();
  const auto [lineLeft, lineRight] =
      exclusion_.lineEdgesWithShapes(rect, left, left + childAvailable_.inlineSize, top, top + lineBlockSize);
  edges.lineLeftOffset = lineLeft - left;
  edges.lineRightOffset = lineRight - left;
  return edges;
}

// inline_lines.h asks whether lines moved down in the band could get wider, that is whether the line is not below the
// shapes yet: the opposite of Blink's name for the same thing. A float placed on the line is the same question for the
// layouter: the line it just made may not be the line it should have made.
bool BlockLayoutAlgorithm::isBlockDeltaBelowShapes(const LineOpportunityBand& band, LayoutUnit blockDelta) {
  if (floatPlacedOnLine_) {
    floatPlacedOnLine_ = false;
    return true;
  }
  if (!exclusion_.hasShapes()) return false;
  const LayoutUnit top = fragmentBfcBlockOffset() + band.blockStart + blockDelta;
  for (const ExclusionArea& area : exclusion_.areas())
    if (area.shape && top < area.rect.end.blockOffset) return true;
  return false;
}

std::optional<LineLayoutOpportunity> BlockLayoutAlgorithm::placeFloatOnLine(LayoutBox& child, LayoutUnit,
                                                                           const LineLayoutOpportunity& current) {
  // CSS 2.1 §9.5.1 rule 5 and §9.5.2: if it would go lower than this line anyway, it goes after it. Where a block in an
  // inline may be what is next there is no such thing as after the line (InlineLinesLayouter leaves the floats of that line
  // alone), so it goes now, where it would go anyway, without narrowing anything.
  const LayoutUnit lineTop = fragmentBfcBlockOffset() + currentLineTop_;
  const bool goesLower = exclusion_.lastFloatBlockStart() > lineTop ||
                         exclusion_.clearanceOffset(resolvedClear(child.style(), wd_.direction)) > lineTop;
  if (goesLower && !inlineHasBlocks_) return std::nullopt;
  if (!isBfcResolved()) {
    builder_.addAdjoiningObjectTypes(resolvedFloat(child.style(), wd_.direction) == style::EFloat::Right ? kAdjoiningFloatRight
                                                                                                        : kAdjoiningFloatLeft);
    if (!space_.forcedBfcBlockOffset()) abortWhenBfcBlockOffsetUpdated_ = true;
  }
  const LayoutUnit left = contentLineLeft();
  placeFloat(child, {left, lineTop});
  floatPlacedOnLine_ = true;
  if (goesLower) return current;
  LineOpportunityBand band;
  band.blockStart = currentLineTop_;
  return lineOpportunityIn(band, currentLineBlockSize_, LayoutUnit());
}

void BlockLayoutAlgorithm::placeFloatAfterLine(LayoutBox& child, LayoutUnit nextLineBlockOffset) {
  if (!isBfcResolved()) {
    builder_.addAdjoiningObjectTypes(resolvedFloat(child.style(), wd_.direction) == style::EFloat::Right ? kAdjoiningFloatRight
                                                                                                        : kAdjoiningFloatLeft);
    if (!space_.forcedBfcBlockOffset()) abortWhenBfcBlockOffsetUpdated_ = true;
  }
  placeFloat(child, {contentLineLeft(), fragmentBfcBlockOffset() + nextLineBlockOffset});
}

// CSS Inline 3 §6.3: the block-start edge of the first line goes to the `text-box-edge` metric of the block's font, so
// the line moves up by how much its ascent is more than that. The line has to go in the right place the first time, so
// its metrics come from a line laid out on the side.
LayoutUnit BlockLayoutAlgorithm::firstLineTrim(InlineNode node) const {
  class NoFloats final : public InlineLayoutClient {
   public:
    LayoutUnit floatInlineSize(LayoutBox&) override { return LayoutUnit(); }
    std::optional<LineLayoutOpportunity> placeFloatOnLine(LayoutBox&, LayoutUnit, const LineLayoutOpportunity&) override {
      return std::nullopt;
    }
    std::vector<LineOpportunityBand> lineOpportunities(LayoutUnit, LayoutUnit) override { return {}; }
    void placeFloatAfterLine(LayoutBox&, LayoutUnit) override {}
  } noFloats;
  ConstraintSpaceBuilder b(space_, wd_, true);
  b.setAvailableSize(space_.availableSize());
  b.setPercentageResolutionSize(space_.percentageResolutionSize());
  b.setCacheSlot(CacheSlot::Measure);
  const ConstraintSpace measure = b.toConstraintSpace();
  BoxFragmentBuilder scratch(node_, measure, wd_);
  scratch.setInlineSize(inlineSize_);
  scratch.setBorders(borders_);
  scratch.setPadding(padding_);
  InlineLinesLayouter lines(node, measure, nullptr, scratch, &noFloats);
  while (!lines.isFinished()) {
    const InlineLineResult line = lines.layoutNextLine(LayoutUnit());
    if (line.blockInInline || line.isEmptyLine) {
      if (line.blockInInline) return LayoutUnit();
      continue;
    }
    const fonts::ScaledMetrics& metrics = style_.primaryFontMetrics();
    const style::TextBoxEdge& edge = style_.textBoxEdge();
    using Edge = style::TextBoxEdge::Edge;
    const float over = edge.over == Edge::Cap ? metrics.capHeight : edge.over == Edge::Ex ? metrics.xHeight : metrics.ascent;
    return line.metrics.ascent + centralBaselineOffset() - LayoutUnit::fromFloatCeil(over);
  }
  return LayoutUnit();
}

// The metrics of a line in vertical text are around the central baseline, and the edges are measured from the alphabetic one.
LayoutUnit BlockLayoutAlgorithm::centralBaselineOffset() const {
  if (fontBaselineOf(style_) != FontBaseline::Central) return LayoutUnit();
  const fonts::ScaledMetrics& metrics = style_.primaryFontMetrics();
  return LayoutUnit((metrics.ascent - metrics.descent) / 2);
}

LayoutUnit BlockLayoutAlgorithm::lastLineTrim(const InlineLineResult& line) const {
  const fonts::ScaledMetrics& metrics = style_.primaryFontMetrics();
  using Edge = style::TextBoxEdge::Edge;
  const float under = style_.textBoxEdge().under == Edge::Alphabetic ? 0 : metrics.descent;
  return line.metrics.descent - centralBaselineOffset() - LayoutUnit::fromFloatCeil(under);
}

BlockLayoutAlgorithm::Status BlockLayoutAlgorithm::handleInlineChildren(InlineNode node, PreviousInflowPosition& previous) {
  node.prepareLayoutIfNeeded();
  const RefPtr<const InlineItemsData>& data = node.itemsData();
  if (!data) return Status::Success;
  // A formatting context with something on its lines ends the collapsing of margins through this box. An empty one only
  // has floats and out-of-flow boxes in it, which go by the expected offset (CSS 2.1 §9.4.2, §8.3.1). Blocks in inlines
  // that come first are not on lines: their margins collapse through this box as for any block child (CSS Display 3 §2.2,
  // `<a><h1>Title</h1></a>`), until what comes after them has to know where it is. Clearance of this box comes between its
  // margins and theirs (as measured; a clearance it only inherits from a parent does not).
  size_t leadingBlocks = 0;
  bool contentAfterLeadingBlocks = false;
  for (const InlineItem& item : data->items) {
    if (item.type == InlineItem::Type::BlockInInline) {
      ++leadingBlocks;
    } else if (!item.isEmptyItem && item.type != InlineItem::Type::ListMarker) {
      contentAfterLeadingBlocks = true;
      break;
    }
  }
  const bool hasOwnClearance = hasClearance(style_) && space_.hasClearanceOffset() && !space_.forcedBfcBlockOffset() &&
                               nextBorderEdge(previous) < space_.clearanceOffset();
  if (!data->isEmptyInline && (!leadingBlocks || hasOwnClearance) && !resolveBfcBlockOffset(previous)) return Status::Abort;
  inlineHasFloats_ = data->hasFloats;
  inlineHasBlocks_ = data->hasBlockInInline;
  LayoutUnit trim;
  if (trimStart_ && !data->isEmptyInline) trim = firstLineTrim(node);
  // A formatting context with nothing on its lines and no floats has nothing to ask the block flow. Empty inline boxes in
  // it have no line box to go in then; the geometry mapper puts them at the start of the content box.
  const bool asksFloats = !data->isEmptyInline || data->hasFloats;
  InlineLinesLayouter lines(node, space_, nullptr, builder_, asksFloats ? this : nullptr);
  bool firstLine = true;
  // CSS Inline 3 §5.4 (Blink's InitialLetterClearanceOffset): the lines after an initial letter that sank out of its own
  // paragraph start below it; the block with those lines stays where it is.
  const LayoutUnit letterEnd = exclusion_.initialLetterClearance();
  if (letterEnd != LayoutUnit::min() && !data->isEmptyInline) exclusion_.clearInitialLetterClearance();
  while (!lines.isFinished()) {
    LayoutUnit at = isBfcResolved() ? previous.logicalBlockOffset + previous.marginStrut.sum() : LayoutUnit();
    if (firstLine) {
      at += firstLinePush_ - trim;
      if (letterEnd != LayoutUnit::min() && !data->isEmptyInline) at = gfx::layoutMax(at, letterEnd - fragmentBfcBlockOffset());
    }
    InlineLineResult line = lines.layoutNextLine(at);
    if (line.blockInInline) {
      // CSS Display 3 §2.2: a block in an inline is a block-level child like any other, on a line of its own.
      LayoutBox& child = *line.blockInInline;
      if (handleBlockChild(child, previous) != Status::Success) return Status::Abort;
      lines.placedBlockInInline(child, lastChildRect_);
      if (placedInflowContent_) firstLine = false;
      else if (hasOwnClearance) previous.selfCollapsingChildHadClearance = true;  // its margins stay inside, as measured
      if (leadingBlocks && !--leadingBlocks && contentAfterLeadingBlocks && !resolveBfcBlockOffset(previous)) return Status::Abort;
      continue;
    }
    if (line.isEmptyLine) continue;
    if (line.isHiddenByLineClamp) {
      if (!clampBlockEnd_) clampBlockEnd_ = previous.logicalBlockOffset;
      continue;
    }
    placedInflowContent_ = true;
    if (unpositionedMarker_ && line.baseline) {
      // CSS Lists 3 §3.5: the marker's baseline on the line's. A marker reaching further above it needs the line lower,
      // and the line is placed already: another pass.
      const RefPtr<const LayoutResult> markerResult = layoutMarker(*unpositionedMarker_);
      const LayoutUnit ascent = markerAscent(*markerResult);
      const LayoutUnit top = *line.baseline - ascent;
      if (top < line.blockOffset && firstLinePush_ == LayoutUnit()) firstLinePushNeeded_ = line.blockOffset - top;
      addMarker(*unpositionedMarker_, *markerResult, top);
      unpositionedMarker_ = nullptr;
    }
    firstLine = false;
    trimStart_ = false;
    previous.logicalBlockOffset = line.blockEnd();
    previous.marginStrut = MarginStrut();
    previous.selfCollapsingChildHadClearance = false;
    // As measured, the lines still count for what a scroll container can scroll to as if the first one had not moved up.
    if (trim != LayoutUnit()) builder_.setUntrimmedLinesBlockEnd(previous.logicalBlockOffset + trim);
    const bool lastShown = linesUntilClamp_ && static_cast<int>(lines.linesPlaced()) == *linesUntilClamp_;
    if (trimEnd_ && (lines.isFinished() || lastShown)) previous.logicalBlockOffset -= lastLineTrim(line);
    if (line.baseline) {
      std::optional<LayoutUnit> first = builder_.firstBaseline();
      if (!first) first = line.baseline;
      builder_.setBaselines(first, line.baseline);
    }
    if (line.clearAfter != style::EClear::None) {
      // CSS 2.1 §9.5.2 on <br clear>: the next line goes below the floats.
      const LayoutUnit clearance = exclusion_.clearanceOffset(physicalClear(line.clearAfter, wd_.direction));
      if (clearance != LayoutUnit::min())
        previous.logicalBlockOffset = gfx::layoutMax(previous.logicalBlockOffset, clearance - fragmentBfcBlockOffset());
    }
  }
  if (linesUntilClamp_) *linesUntilClamp_ -= static_cast<int>(lines.linesPlaced());
  // Inline objects have their results in this box's: they are as up to date as it is now (BlockNode::layout looks).
  for (const InlineItem& item : data->items) {
    if (item.object && (item.object->isText() || item.object->isInline())) item.object->clearNeedsLayout();
  }
  // CSS Inline 3 §5: a letter sinking below the last line stays out of the block size. A formatting context holds it, and
  // the next block clears it, as with a float.
  if (const std::optional<LayoutUnit> letterEnd = lines.initialLetterBlockEnd())
    exclusion_.addInitialLetterClearance(fragmentBfcBlockOffset() + *letterEnd);
  return Status::Success;
}

// --- Outside markers (CSS Lists 3 §3.5, Blink's UnpositionedListMarker) --------------------------------------------------

RefPtr<const LayoutResult> BlockLayoutAlgorithm::layoutMarker(LayoutBox& marker) const {
  const style::ComputedStyle& s = marker.style();
  // CSS Lists 3 §3.2 UA rule `::marker { white-space: pre }`: the space in "1. " takes room at the end of its line. The
  // cascade has no such rule, so the text gets it here.
  for (LayoutObject* c = marker.firstChild(); c; c = c->nextSibling()) {
    if (!c->isText() || c->style().whiteSpaceCollapse() == style::EWhiteSpaceCollapse::Preserve) continue;
    style::ComputedStyleBuilder preserved(c->style());
    preserved.setWhiteSpaceCollapse(style::EWhiteSpaceCollapse::Preserve);
    preserved.setTextWrapMode(style::ETextWrapMode::Nowrap);
    c->setStyle(preserved.build(), style::StyleDifference{});
    c->setNeedsLayout();
    c->setIntrinsicSizesDirty();
  }
  ConstraintSpaceBuilder b(space_, WritingDirectionMode(s.writingDirection()), true);
  LogicalSize available = childAvailable_;
  const auto& list = static_cast<const LayoutListMarker&>(marker);
  if (list.isSymbolMarker()) {
    // Blink's ListMarker::WidthOfSymbol: the box of a symbol goes by the font, not by a glyph.
    const int ascent = static_cast<int>(s.primaryFontMetrics().ascent);
    const bool disclosure = s.listStyleType().kind == style::ListStyleType::Kind::CounterStyle &&
                            (s.listStyleType().name == AtomicString("disclosure-open") ||
                             s.listStyleType().name == AtomicString("disclosure-closed"));
    available.inlineSize = s.computedFontSize() == 0 ? LayoutUnit()
                           : disclosure ? LayoutUnit(s.computedFontSize() * 0.66f)
                                        : LayoutUnit((ascent * 2 / 3 + 1) / 2 + 2);
    b.setIsFixedInlineSize(true);
  }
  b.setAvailableSize(available);
  b.setPercentageResolutionSize(childPercent_);
  b.setIsPaintedAtomically(true);
  const ConstraintSpace markerSpace = b.toConstraintSpace();
  return BlockNode(&marker).layout(markerSpace);
}

// Blink's ListMarker::InlineMarginsForOutside: how far from the content edge the marker's start is.
LayoutUnit BlockLayoutAlgorithm::markerInlineOffset(const LayoutBox& marker, LayoutUnit size) const {
  constexpr int kMarkerPadding = 7;
  const style::ComputedStyle& s = marker.style();
  const auto& list = static_cast<const LayoutListMarker&>(marker);
  if (!s.contentData().isNormal()) return -size;
  if (const RefPtr<style::StyleImage> image = list.markerImage(); image && !image->errorOccurred())
    return -size - LayoutUnit(kMarkerPadding);
  if (list.isSymbolMarker()) {
    const int offset = static_cast<int>(s.primaryFontMetrics().ascent) * 2 / 3;
    return LayoutUnit(-offset - kMarkerPadding - 1);
  }
  return -size;
}

LayoutUnit BlockLayoutAlgorithm::markerAscent(const LayoutResult& result) const {
  const PhysicalBoxFragment& fragment = result.fragment();
  return fragment.firstBaseline().value_or(toLogicalSize(fragment.size(), wd_.mode).blockSize);
}

// Blink's ComputeIntrudedFloatOffset: the marker keeps its distance from the line, and the line goes around the floats that
// came before this box. Its own floats are not in the space it was given, and do not move the marker (as measured).
LayoutUnit BlockLayoutAlgorithm::markerFloatOffset(LayoutUnit blockOffset) const {
  const ExclusionSpace& before = space_.exclusionSpace();
  if (!before.hasFloats()) return LayoutUnit();
  const BfcOffset origin{contentLineLeft(), fragmentBfcBlockOffset() + blockOffset};
  const LayoutOpportunity o = before.findLayoutOpportunity(origin, childAvailable_.inlineSize, LayoutUnit());
  return wd_.isLtr() ? o.start.lineOffset - origin.lineOffset
                     : origin.lineOffset + childAvailable_.inlineSize - o.lineEndOffset();
}

void BlockLayoutAlgorithm::addMarker(LayoutBox& marker, const LayoutResult& result, LayoutUnit blockOffset) {
  const LogicalSize size = toLogicalSize(result.fragment().size(), wd_.mode);
  // Outside the principal box, so from its border edge, whatever padding it has (as measured).
  builder_.addResult(result, {markerInlineOffset(marker, size.inlineSize) + markerFloatOffset(blockOffset), blockOffset});
}

bool BlockLayoutAlgorithm::positionListMarkerAtChild(const LayoutResult& result, LayoutUnit& contentBlockOffset,
                                                     PreviousInflowPosition& previous) {
  if (!unpositionedMarker_) return true;
  // CSS Lists 3 §3.5: aligned with the first line of the content; content without a baseline leaves it to the next child.
  const std::optional<LayoutUnit> baseline = result.fragment().firstBaseline();
  if (!baseline) return true;
  if (!isBfcResolved() && !resolveBfcBlockOffset(previous)) return false;
  const RefPtr<const LayoutResult> markerResult = layoutMarker(*unpositionedMarker_);
  const LayoutUnit adjust = *baseline - markerAscent(*markerResult);
  addMarker(*unpositionedMarker_, *markerResult, contentBlockOffset + adjust.clampNegativeToZero());
  // A marker reaching further above its baseline than the content pushes the content down.
  if (adjust < LayoutUnit()) contentBlockOffset -= adjust;
  unpositionedMarker_ = nullptr;
  return true;
}

// Without any line or baseline the marker goes at the top, and the list item is at least as tall (csswg-drafts#2417 and
// #2418, Blink's AddToBoxWithoutLineBoxes).
bool BlockLayoutAlgorithm::positionListMarkerWithoutLineBoxes(PreviousInflowPosition& previous) {
  if (!isBfcResolved() && !resolveBfcBlockOffset(previous)) return false;
  const RefPtr<const LayoutResult> markerResult = layoutMarker(*unpositionedMarker_);
  addMarker(*unpositionedMarker_, *markerResult, intrinsicBlockSize_);
  intrinsicBlockSize_ += toLogicalSize(markerResult->fragment().size(), wd_.mode).blockSize;
  unpositionedMarker_ = nullptr;
  return true;
}

// --- The end -------------------------------------------------------------------------------------------------------------

// HTML quirks "the html element fills the viewport" and "the body element fills the html element": in quirks mode their
// block size counts as the viewport's without margins, also for what percentages resolve against.
LayoutUnit BlockLayoutAlgorithm::defaultBlockSize() const {
  if (!isQuirkyAndFillsViewport(*box_) || space_.availableSize().blockSize == kIndefiniteSize) return kIndefiniteSize;
  const LayoutUnit margins = computePhysicalMargins(style_, space_.marginPaddingPercentageBase()).toLogical(wd_).blockSum();
  return gfx::layoutMax((space_.availableSize().blockSize - margins).clampNegativeToZero(), bsp_.blockSum());
}

LayoutUnit BlockLayoutAlgorithm::clampIntrinsicBlockSize(const MarginStrut& endStrut) const {
  // CSS Containment 2 §3.1 and CSS Sizing 4 §5.2: size containment sizes as empty, or as contain-intrinsic-size says.
  if (shouldApplyBlockSizeContainment(*box_)) {
    const LayoutUnit overriding = overrideIntrinsicContentBlockSize(*box_);
    return bsp_.blockSum() + (overriding != kIndefiniteSize ? overriding : LayoutUnit());
  }
  if (!isQuirkyAndFillsViewport(*box_) || !logicalHeightLength(style_, LengthKind::Main).isAuto() ||
      space_.availableSize().blockSize == kIndefiniteSize) {
    return intrinsicBlockSize_;
  }
  // The body's margins count as far as they collapsed out of it: what it has pushed itself down by, and what its end
  // margin adds below.
  LayoutUnit margins;
  if (!space_.isNewFormattingContext() && !box_->isDocumentElement() && isBfcResolved()) {
    const BoxStrut own = computePhysicalMargins(style_, space_.marginPaddingPercentageBase()).toLogical(wd_);
    MarginStrut body = endStrut;
    body.append(own.blockEnd, false);
    margins = *builder_.bfcBlockOffset() - space_.bfcOffset().blockOffset + body.sum();
  } else {
    margins = computePhysicalMargins(style_, space_.marginPaddingPercentageBase()).toLogical(wd_).blockSum();
  }
  return gfx::layoutMax(intrinsicBlockSize_, space_.availableSize().blockSize - margins);
}

RefPtr<const LayoutResult> BlockLayoutAlgorithm::finishLayout(PreviousInflowPosition& previous) {
  const auto abort = [&]() { return builder_.abort(LayoutResult::Status::BfcBlockOffsetResolved); };
  if (unpositionedMarker_ && !positionListMarkerWithoutLineBoxes(previous)) return abort();
  // CSS Box 4 §3.2 margin-trim at the end edge.
  if (style_.marginTrim() & style::MarginTrim::kBlockEnd) previous.marginStrut = MarginStrut();
  MarginStrut endStrut = previous.marginStrut;
  // CSS 2.1 §10.6.7: a new formatting context grows to hold its floats.
  if (space_.isNewFormattingContext()) {
    intrinsicBlockSize_ = gfx::layoutMax(intrinsicBlockSize_, exclusion_.clearanceOffset(style::EClear::Both));
    intrinsicBlockSize_ = gfx::layoutMax(intrinsicBlockSize_, exclusion_.initialLetterClearance());
  }
  // CSS 2.1 §8.3.1: the end margin strut stays inside when something separates it from the parent's end margin (border,
  // padding, clearance of a self-collapsing child and the self-collapsing siblings after it) or this is a new formatting
  // context.
  if (bsp_.blockEnd != LayoutUnit() || previous.selfCollapsingChildHadClearance || space_.isNewFormattingContext()) {
    const LayoutUnit strutSum = isQuirkyContainer(*box_) ? endStrut.quirkyContainerSum() : endStrut.sum();
    if (!isBfcResolved()) {
      if (!resolveBfcBlockOffset(previous)) return abort();
    } else {
      intrinsicBlockSize_ = gfx::layoutMax(intrinsicBlockSize_, previous.logicalBlockOffset + strutSum);
    }
    intrinsicBlockSize_ += bsp_.blockEnd;
    endStrut = MarginStrut();
  } else {
    intrinsicBlockSize_ = gfx::layoutMax(intrinsicBlockSize_, previous.logicalBlockOffset);
  }
  if (clampBlockEnd_) {
    intrinsicBlockSize_ = *clampBlockEnd_ + bsp_.blockEnd;
    endStrut = MarginStrut();
    builder_.setEndsAtLineClamp();
  }
  intrinsicBlockSize_ = clampIntrinsicBlockSize(endStrut);
  const LayoutUnit blockSize = computeBlockSizeForFragment(space_, node_, bp_, intrinsicBlockSize_, inlineSize_);
  builder_.setIntrinsicBlockSize(intrinsicBlockSize_);
  builder_.setFragmentBlockSize(blockSize);
  // A box with a block size is solid: it knows where it is. Its end margin collapses with its last child's only when
  // its height is the content's (CSS 2.1 §8.3.1).
  if (blockSize != LayoutUnit()) {
    if (!resolveBfcBlockOffset(previous)) return abort();
    if (blockSize != intrinsicBlockSize_ || !logicalHeightLength(style_, LengthKind::Main).isAuto()) endStrut = MarginStrut();
  }
  builder_.setEndMarginStrut(endStrut);
  if (!isBfcResolved()) {
    // CSS 2.1 §8.3.1: margins collapse through this box. A position it has been told still goes in, for its children.
    builder_.setIsSelfCollapsing();
    if (space_.forcedBfcBlockOffset()) {
      builder_.setBfcBlockOffset(*space_.forcedBfcBlockOffset());
      builder_.resetAdjoiningObjectTypes();
    }
  }
  // CSS Contain 2 §3.2: layout containment leaves no baselines to the outside. CSS 2.1 §10.8.1: an inline-block that is a
  // scroll container has its bottom margin edge as baseline: the inline layout around it does that without one, for a
  // block inside one it goes in here.
  if (style::containFlags(style_).layout) {
    builder_.setBaselines(std::nullopt, std::nullopt);
  } else if (space_.baselineAlgorithmType() == BaselineAlgorithmType::InlineBlock && box_->isScrollContainer()) {
    const LayoutUnit marginEnd = computePhysicalMargins(style_, space_.marginPaddingPercentageBase()).toLogical(wd_).blockEnd;
    builder_.setBaselines(builder_.firstBaseline(), box_->isInlineLevel() ? std::nullopt : std::optional<LayoutUnit>(blockSize + marginEnd));
  }
  // Whether another block size around us changes this result (BlockNode::layout), through our own size or children that
  // see through us.
  const bool passesThrough = box_->isAnonymousBox() || usesParentPercentageResolutionBlockSizeForChildren(*box_);
  const bool own = hasPercentOrStretch(logicalHeightLength(style_, LengthKind::Main)) ||
                   hasPercentOrStretch(logicalHeightLength(style_, LengthKind::Min)) ||
                   hasPercentOrStretch(logicalHeightLength(style_, LengthKind::Max)) || isQuirkyAndFillsViewport(*box_);
  if (own) builder_.setHasDescendantThatDependsOnPercentageBlockSize();
  else if (!passesThrough) builder_.clearHasDescendantThatDependsOnPercentageBlockSize();
  builder_.setExclusionSpace(space_.isNewFormattingContext() ? ExclusionSpace() : exclusion_);
  builder_.setLinesUntilClamp(space_.lineClampCount() ? linesUntilClamp_ : std::nullopt);
  return builder_.toBoxFragment();
}

// --- Entry points --------------------------------------------------------------------------------------------------------

namespace {

// A symbol marker has no glyph, the box its symbol is painted in goes by the font (Blink makes a shape result of spaces of
// ListMarker::WidthOfSymbol), so nothing of a fallback font changes the line: one line box with one text fragment.
RefPtr<const LayoutResult> layoutSymbolMarker(const BlockNode& node, const ConstraintSpace& space) {
  LayoutBox* box = node.box();
  const style::ComputedStyle& s = box->style();
  const WritingDirectionMode wd = space.writingDirection();
  BoxFragmentBuilder builder(node, space, wd);
  builder.setBfcLineOffset(LayoutUnit());
  builder.setBfcBlockOffset(LayoutUnit());
  const LayoutUnit inlineSize = space.availableSize().inlineSize;
  const FontHeight line = inlineBoxHeight(s);
  const fonts::ScaledMetrics& metrics = s.primaryFontMetrics();
  const FontHeight font{LayoutUnit(metrics.ascent), LayoutUnit(metrics.descent)};
  const LayoutUnit lineHeight = line.lineHeight().clampNegativeToZero();
  builder.setInlineSize(inlineSize);
  builder.setFragmentBlockSize(lineHeight);
  builder.setIntrinsicBlockSize(lineHeight);
  LayoutObject* textObject = box->firstChild();
  while (textObject && !textObject->isText()) textObject = textObject->nextSibling();
  if (textObject) {
    auto& text = static_cast<LayoutText&>(*textObject);
    PhysicalTextFragment::Init textInit;
    textInit.text = &text;
    textInit.size = toPhysicalSize({inlineSize, font.lineHeight()}, wd.mode);
    textInit.textType = PhysicalTextFragment::TextType::Symbol;
    textInit.metrics = font;
    PhysicalLineBoxFragment::Init lineInit;
    lineInit.containingBlock = box;
    lineInit.size = toPhysicalSize({inlineSize, lineHeight}, wd.mode);
    lineInit.metrics = line;
    lineInit.baseDirection = wd.direction;
    const WritingModeConverter converter(wd, lineInit.size);
    const PhysicalSize textSize = textInit.size;
    lineInit.children.push_back({PhysicalTextFragment::create(std::move(textInit)),
                                 converter.toPhysical({LayoutUnit(), line.ascent - font.ascent}, textSize)});
    builder.addChild(PhysicalLineBoxFragment::create(std::move(lineInit)), {});
    if (space.cacheSlot() != CacheSlot::Measure) {
      text.clearFragmentRefs();
      text.addFragmentRef({box, 0, 0, 0});
    }
  }
  builder.setBaselines(line.ascent, line.ascent);
  return builder.toBoxFragment();
}

}  // namespace

RefPtr<const LayoutResult> layoutBlockFlow(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  if (node.box()->isListMarker() && static_cast<const LayoutListMarker*>(node.box())->isSymbolMarker())
    return layoutSymbolMarker(node, space);
  BlockLayoutAlgorithm algorithm(node, space, token, LayoutUnit());
  RefPtr<const LayoutResult> result = algorithm.layout();
  if (!algorithm.firstLinePushNeeded()) return result;
  BlockLayoutAlgorithm again(node, space, token, *algorithm.firstLinePushNeeded());
  return again.layout();
}

// CSS Sizing 3 §4-§5 and CSS 2.1 §10.3.5: the widest child. Floats sit side by side until `clear` or a block-level box
// that cannot be beside them starts a new row; a new formatting context can be beside them (Blink's
// BlockLayoutAlgorithm::ComputeMinMaxSizes). Percentages of padding and margins count as 0 here.
MinMaxSizesResult computeMinMaxSizesBlockFlow(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  LayoutBox* box = node.box();
  const style::ComputedStyle& s = box->style();
  const WritingDirectionMode wd = space.writingDirection();
  const BoxStrut bp = computeBorders(space, node) + computePadding(space, s);
  MinMaxSizes sizes;
  bool dependsOnBlockConstraints = false;
  LayoutUnit floatLeft, floatRight;
  const auto commitFloats = [&](bool left, bool right) {
    sizes.maxSize = gfx::layoutMax(sizes.maxSize, floatLeft + floatRight);
    if (left) floatLeft = LayoutUnit();
    if (right) floatRight = LayoutUnit();
  };
  const TextDirection direction = wd.direction;
  // Nothing of this box's inline size is known here: percentages of children are of an indefinite size (CSS Sizing 3
  // §5.2.1).
  ConstraintSpaceBuilder forInline(space, wd, true);
  forInline.setAvailableSize({kIndefiniteSize, space.availableSize().blockSize});
  forInline.setPercentageResolutionSize({kIndefiniteSize, space.percentageResolutionSize().blockSize});
  const ConstraintSpace inlineSpace = forInline.toConstraintSpace();
  if (box->hasInlineChildren()) {
    const MinMaxSizesResult run = InlineNode(box).computeMinMaxSizes(wd.mode, inlineSpace, type);
    sizes.encompass(run.sizes);
    dependsOnBlockConstraints = run.dependsOnBlockConstraints;
  } else {
    for (LayoutObject* c = box->firstChild(); c;) {
      if (c->isListMarker() || c->isOutOfFlowPositioned()) {
        c = c->nextSibling();
        continue;
      }
      if (c->isInlineLevel() || !c->isBox()) {
        LayoutObject* end = c;
        while (end && (end->isInlineLevel() || !end->isBox() || end->isFloating() ||
                       (end->isOutOfFlowPositioned() && !end->isListMarker()))) {
          end = end->nextSibling();
        }
        InlineNode run(box, c, end);
        MinMaxSizes runSizes = run.computeMinMaxSizes(wd.mode, inlineSpace, type).sizes;
        sizes.minSize = gfx::layoutMax(sizes.minSize, runSizes.minSize);
        sizes.maxSize = gfx::layoutMax(sizes.maxSize, runSizes.maxSize + floatLeft + floatRight);
        floatLeft = floatRight = LayoutUnit();
        c = end;
        continue;
      }
      auto* child = static_cast<LayoutBox*>(c);
      c = c->nextSibling();
      const style::ComputedStyle& cs = child->style();
      const bool isNewFc = establishesNewFormattingContextAfterPropagation(*child) || cs.writingMode() != wd.mode;
      const style::EClear clear = resolvedClear(cs, direction);
      if (clear != style::EClear::None && (floatLeft != LayoutUnit() || floatRight != LayoutUnit())) {
        commitFloats(clear == style::EClear::Both || clear == style::EClear::Left,
                     clear == style::EClear::Both || clear == style::EClear::Right);
      }
      ConstraintSpaceBuilder b(space, WritingDirectionMode(cs.writingDirection()), isNewFc);
      b.setAvailableSize({kIndefiniteSize, space.availableSize().blockSize});
      b.setPercentageResolutionSize({kIndefiniteSize, space.percentageResolutionSize().blockSize});
      const ConstraintSpace childSpace = b.toConstraintSpace();
      const MinMaxSizesResult result = BlockNode(child).computeMinMaxSizes(wd.mode, type, childSpace);
      dependsOnBlockConstraints = dependsOnBlockConstraints || result.dependsOnBlockConstraints;
      const BoxStrut margins = computeMarginsInContainer(cs, LayoutUnit(), wd);
      const LayoutUnit outerMin = result.sizes.minSize + margins.inlineSum();
      const LayoutUnit outerMax = result.sizes.maxSize + margins.inlineSum();
      sizes.minSize = gfx::layoutMax(sizes.minSize, outerMin);
      if (child->isFloating()) {
        (resolvedFloat(cs, direction) == style::EFloat::Right ? floatRight : floatLeft) += outerMax;
        continue;
      }
      if (isNewFc) {
        // Margins go under floats on their side: whichever reaches further counts.
        const LayoutUnit left = gfx::layoutMax(floatLeft, margins.lineLeft(direction));
        const LayoutUnit right = gfx::layoutMax(floatRight, margins.lineRight(direction));
        sizes.maxSize = gfx::layoutMax(sizes.maxSize, left + result.sizes.maxSize + right);
      } else {
        commitFloats(false, false);
        sizes.maxSize = gfx::layoutMax(sizes.maxSize, outerMax);
      }
      floatLeft = floatRight = LayoutUnit();
    }
    commitFloats(false, false);
  }
  sizes.maxSize = gfx::layoutMax(sizes.maxSize, sizes.minSize);
  // Negative margins can make it come out below zero.
  sizes.encompass({LayoutUnit(), LayoutUnit()});
  sizes += bp.inlineSum();
  return {sizes, dependsOnBlockConstraints};
}

}  // namespace web::layout
