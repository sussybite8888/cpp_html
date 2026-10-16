// Wave-0 block flow (docs/design/layout.md §9, §15): children stacked in the block direction with CSS 2.1 §8.3.1
// sibling and parent/child margin collapsing, auto inline margins (§10.3.3), relative offsets (§9.4.3), floats placed
// at the line-left/right edge without wrapping, out-of-flow candidates at their static position, and runs of inline
// children laid out by InlineLayoutAlgorithm. Created by w0-layout; replaced by layout-block-sizing.
#include "layout/fragment/box_fragment_builder.h"
#include "layout/inline/inline_layout_algorithm.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

void appendStrut(MarginStrut& to, const MarginStrut& from) {
  to.append(from.positiveMargin, false);
  to.append(from.negativeMargin, false);
  to.append(from.quirkyPositiveMargin, true);
}

bool isCollapsibleWhitespace(const LayoutObject& o) {
  return o.isText() && static_cast<const LayoutText&>(o).isWhitespaceOnly() &&
         o.style().whiteSpaceCollapse() == style::EWhiteSpaceCollapse::Collapse;
}

// The first in-flow child that generates content, skipping floats, out-of-flow boxes and collapsible white space.
LayoutObject* firstInFlowChild(const LayoutBox& box) {
  for (LayoutObject* c = box.firstChild(); c; c = c->nextSibling())
    if (!c->isFloating() && !c->isOutOfFlowPositioned() && !isCollapsibleWhitespace(*c)) return c;
  return nullptr;
}

bool startMarginCollapsesThrough(const LayoutBox& box, const BoxStrut& bp) {
  return !box.establishesNewFormattingContext() && bp.blockStart == LayoutUnit();
}

// CSS 2.1 §8.3.1: the top margin of a box collapses with the top margin of its first in-flow block child when the
// box has no top border, padding or clearance and is not a formatting context root.
void appendCollapsedStartMargins(const LayoutBox& box, const ConstraintSpace& space, MarginStrut& strut) {
  const style::ComputedStyle& s = box.style();
  BoxStrut margins = computeMarginsFor(space, s, space);
  strut.append(margins.blockStart, s.marginTop().isQuirky());
  BoxStrut bp = box.borderWidths().toLogical(space.writingDirection()) + computePadding(space, s);
  if (!startMarginCollapsesThrough(box, bp)) return;
  LayoutObject* first = firstInFlowChild(box);
  if (first && first->isBox() && !first->isInlineLevel())
    appendCollapsedStartMargins(static_cast<const LayoutBox&>(*first), space, strut);
}

PhysicalOffset relativeOffset(const LayoutBox& child, LayoutUnit cbInline, LayoutUnit cbBlock) {
  if (!child.isRelPositioned()) return {};
  const style::ComputedStyle& s = child.style();
  PhysicalOffset o;
  // CSS 2.1 §9.4.3: left wins over right, top over bottom; percentages against the containing block.
  if (s.left().isSpecified()) o.left = resolveLengthOrZero(s.left(), cbInline);
  else if (s.right().isSpecified()) o.left = -resolveLengthOrZero(s.right(), cbInline);
  auto definite = [&](const style::Length& l) {
    return l.isSpecified() && !(l.hasPercent() && cbBlock < LayoutUnit());
  };
  if (definite(s.top())) o.top = resolveLengthOrZero(s.top(), cbBlock);
  else if (definite(s.bottom())) o.top = -resolveLengthOrZero(s.bottom(), cbBlock);
  return o;
}

}  // namespace

RefPtr<const LayoutResult> layoutBlockFlow(const BlockNode& node, const ConstraintSpace& space,
                                           const BlockBreakToken*) {
  LayoutBox* box = node.box();
  const style::ComputedStyle& s = box->style();
  const WritingDirectionMode wd = space.writingDirection();
  BoxFragmentBuilder builder(node, space, wd);
  const BoxStrut borders = computeBorders(space, node), padding = computePadding(space, s);
  const BoxStrut bp = borders + padding;
  builder.setBorders(borders);
  builder.setPadding(padding);
  const LayoutUnit inlineSize = computeInlineSizeForFragment(space, node, bp);
  builder.setInlineSize(inlineSize);
  const LayoutUnit contentInline = (inlineSize - bp.inlineSum()).clampNegativeToZero();
  // The block size children resolve percentages against: definite only when our own block size is.
  LayoutUnit contentBlock = kIndefiniteSize;
  {
    LayoutUnit probe = computeBlockSizeForFragment(space, node, bp, kIndefiniteSize, inlineSize);
    if (probe != kIndefiniteSize && probe >= bp.blockSum()) contentBlock = probe - bp.blockSum();
  }

  const bool isBfcRoot = space.isNewFormattingContext() || box->establishesNewFormattingContext();
  const bool collapseStart = !isBfcRoot && startMarginCollapsesThrough(*box, bp);
  LayoutUnit offset = bp.blockStart;
  MarginStrut strut;
  bool atStart = true;
  std::optional<LayoutUnit> firstBaseline, lastBaseline;

  LayoutObject* child = box->firstChild();
  while (child) {
    if (child->isOutOfFlowPositioned()) {
      auto* oof = static_cast<LayoutBox*>(child);
      LogicalOffset staticPos{bp.inlineStart, offset + strut.sum()};
      oof->setStaticPosition({staticPos, {}, {}});
      builder.addOutOfFlowChildCandidate(BlockNode(oof), staticPos);
      child = child->nextSibling();
      continue;
    }
    if (child->isFloating()) {
      // Wave 0: floats shrink to fit and sit at the line-left/right edge; content does not wrap around them.
      auto* f = static_cast<LayoutBox*>(child);
      ConstraintSpaceBuilder b(space, WritingDirectionMode(f->style().writingDirection()), true);
      b.setAvailableSize({contentInline, kIndefiniteSize});
      b.setPercentageResolutionSize({contentInline, contentBlock});
      ConstraintSpace fs = b.toConstraintSpace();
      RefPtr<const LayoutResult> r = BlockNode(f).layout(fs);
      BoxStrut m = computeMarginsFor(fs, f->style(), fs);
      LayoutUnit width = toLogicalSize(r->fragment().size(), wd.mode).inlineSize;
      const style::EFloat side = f->style().floating();
      const bool right = side == style::EFloat::Right || (side == style::EFloat::InlineEnd && wd.isLtr()) ||
                         (side == style::EFloat::InlineStart && !wd.isLtr());
      LayoutUnit x = right ? bp.inlineStart + contentInline - width - m.inlineEnd : bp.inlineStart + m.inlineStart;
      builder.addResult(*r, {x, offset + strut.sum() + m.blockStart});
      child = child->nextSibling();
      continue;
    }
    if (child->isInlineLevel()) {
      // A run of inline-level children forms one inline formatting context (no anonymous wrapper in wave 0).
      LayoutObject* end = child;
      while (end && (end->isInlineLevel() || end->isOutOfFlowPositioned())) end = end->nextSibling();
      InlineLayoutAlgorithm inlineAlgorithm(InlineNode(box, child, end), space, nullptr, builder);
      const size_t before = builder.childCount();
      LayoutUnit lineTop = offset + strut.sum();
      inlineAlgorithm.setBlockOffset(lineTop);
      inlineAlgorithm.layout();
      if (builder.childCount() != before) {
        offset = inlineAlgorithm.blockEnd();
        strut = MarginStrut();
        atStart = false;
        if (!firstBaseline) firstBaseline = inlineAlgorithm.firstBaseline();
        lastBaseline = inlineAlgorithm.lastBaseline();
      }
      child = end;
      continue;
    }
    // In-flow block-level child.
    auto* c = static_cast<LayoutBox*>(child);
    const style::ComputedStyle& cs = c->style();
    ConstraintSpaceBuilder b(space, WritingDirectionMode(cs.writingDirection()), c->establishesNewFormattingContext());
    b.setAvailableSize({contentInline, contentBlock});
    b.setPercentageResolutionSize({contentInline, contentBlock});
    const bool shrinks = c->formattingContextKind() == FormattingContextKind::Table;
    b.setInlineAutoBehavior(shrinks ? AutoSizeBehavior::FitContent : AutoSizeBehavior::StretchImplicit);
    ConstraintSpace cspace = b.toConstraintSpace();
    BoxStrut margins = computeMarginsFor(cspace, cs, cspace);
    MarginStrut childStrut = strut;
    appendCollapsedStartMargins(*c, cspace, childStrut);
    LayoutUnit childTop = atStart && collapseStart ? bp.blockStart : offset + childStrut.sum();
    RefPtr<const LayoutResult> r = BlockNode(c).layout(cspace);
    LogicalSize size = toLogicalSize(r->fragment().size(), wd.mode);
    // CSS 2.1 §10.3.3: auto inline margins absorb the free space (both auto: centered).
    const bool ltr = wd.isLtr();
    const style::Length& startMargin = ltr ? cs.marginLeft() : cs.marginRight();
    const style::Length& endMargin = ltr ? cs.marginRight() : cs.marginLeft();
    LayoutUnit freeSpace = contentInline - size.inlineSize - margins.inlineSum();
    LayoutUnit inlineOffset = margins.inlineStart;
    if (freeSpace > LayoutUnit() && startMargin.isAuto())
      inlineOffset += endMargin.isAuto() ? freeSpace / 2 : freeSpace;
    PhysicalOffset rel = relativeOffset(*c, contentInline, contentBlock);
    builder.addResult(*r, {bp.inlineStart + inlineOffset + rel.left, childTop + rel.top});
    if (r->isSelfCollapsing()) {
      // Its margins collapse with the following ones; when they were hoisted to our parent they are consumed.
      strut = atStart && collapseStart ? MarginStrut() : childStrut;
      if (!(atStart && collapseStart)) appendStrut(strut, r->endMarginStrut());
      child = child->nextSibling();
      continue;
    }
    if (const auto& fb = r->fragment().firstBaseline(); fb && !firstBaseline) firstBaseline = childTop + *fb;
    if (const auto& lb = r->fragment().lastBaseline()) lastBaseline = childTop + *lb;
    offset = childTop + size.blockSize;
    strut = r->endMarginStrut();
    atStart = false;
    child = child->nextSibling();
  }

  // CSS 2.1 §8.3.1: the last child's bottom margin collapses through an auto-height box without bottom border or
  // padding; otherwise it is contained.
  const BoxStrut ownMargins = computeMarginsFor(space, s, space);
  const bool autoHeight = logicalHeightLength(s, LengthKind::Main).isAuto();
  MarginStrut endStrut;
  LayoutUnit contentEnd = offset;
  if (!isBfcRoot && bp.blockEnd == LayoutUnit() && autoHeight && !atStart) {
    endStrut = strut;
  } else if (!(atStart && !isBfcRoot && bp.blockSum() == LayoutUnit() && autoHeight)) {
    contentEnd = offset + strut.sum();
  }
  endStrut.append(ownMargins.blockEnd, s.marginBottom().isQuirky());
  const LayoutUnit intrinsic = contentEnd + bp.blockEnd;
  const LayoutUnit blockSize = computeBlockSizeForFragment(space, node, bp, intrinsic, inlineSize);
  if (atStart && !isBfcRoot && blockSize == LayoutUnit()) {
    builder.setIsSelfCollapsing();  // CSS 2.1 §8.3.1: top and bottom margins collapse through the empty box
    appendStrut(endStrut, strut);
  }
  builder.setIntrinsicBlockSize(intrinsic);
  builder.setFragmentBlockSize(blockSize);
  builder.setEndMarginStrut(endStrut);
  // CSS 2.1 §10.8.1: inline-blocks with overflow other than visible take their bottom margin edge as baseline.
  if (!(space.baselineAlgorithmType() == BaselineAlgorithmType::InlineBlock && box->isScrollContainer()))
    builder.setBaselines(firstBaseline, lastBaseline);
  return builder.toBoxFragment();
}

// CSS Sizing 3 §5: block containers take the largest contribution of their children (inline runs measured by
// InlineNode), plus borders and padding (percentages resolve against 0).
MinMaxSizesResult computeMinMaxSizesBlockFlow(const BlockNode& node, const ConstraintSpace& space,
                                              MinMaxSizesType type) {
  LayoutBox* box = node.box();
  MinMaxSizes result;
  for (LayoutObject* c = box->firstChild(); c;) {
    if (c->isOutOfFlowPositioned()) { c = c->nextSibling(); continue; }
    if (c->isInlineLevel()) {
      LayoutObject* end = c;
      while (end && (end->isInlineLevel() || end->isOutOfFlowPositioned())) end = end->nextSibling();
      InlineNode run(box, c, end);
      result.encompass(run.computeMinMaxSizes(space.writingDirection().mode, space, type).sizes);
      c = end;
      continue;
    }
    auto* child = static_cast<LayoutBox*>(c);
    MinMaxSizes sizes = BlockNode(child).computeMinMaxSizes(space.writingDirection().mode, type, space).sizes;
    sizes += computePhysicalMargins(child->style(), LayoutUnit()).toLogical(space.writingDirection()).inlineSum();
    result.encompass(sizes);
    c = c->nextSibling();
  }
  BoxStrut bp = box->borderWidths().toLogical(space.writingDirection()) +
                computePhysicalPadding(box->style(), LayoutUnit()).toLogical(space.writingDirection());
  result += bp.inlineSum();
  return {result, false};
}

}  // namespace web::layout
