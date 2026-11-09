// Grid items: their alignment (CSS Grid 2 §11, Box Alignment 3 §6), constraint spaces and size contributions (§12.5, §6.6), and
// how the items of subgrids take part in sizing the tracks they share (§9). Owned by layout-grid.
#include <algorithm>

#include "layout/container/container_hook.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/grid/grid_node.h"
#include "layout/inline/lines/line_metrics.h"
#include "layout/length_utils.h"
#include "style/types/box.h"

namespace web::layout {

namespace {

bool isMarginAuto(const style::ComputedStyle& s, GridAxisDirection d, bool start) {
  const bool leftOrTop = start != d.reversed;
  if (d.horizontal) return (leftOrTop ? s.marginLeft() : s.marginRight()).isAuto();
  return (leftOrTop ? s.marginTop() : s.marginBottom()).isAuto();
}

// §6.6: a preferred size that the track sizes decide.
bool behavesAsAutoForMinimum(const style::Length& l) {
  using T = style::Length::Type;
  return l.isAuto() || l.type() == T::FitContent || l.type() == T::Stretch || l.type() == T::Content || l.type() == T::CalcSize ||
         l.hasPercent();
}

LayoutUnit spanSizeIn(const GridAxisState& st, const GridSpan& span) {
  if (!st.hasGeometry() || span.size() <= 0 || span.end > st.trackCount) return kIndefiniteSize;
  if (st.lastIndefinite[span.end - 1] >= span.start) return kIndefiniteSize;
  return (st.offsets[span.end - 1] + st.sizes[span.end - 1] - st.offsets[span.start]).clampNegativeToZero();
}

LayoutUnit along(const BoxStrut& s, GridAxis a, bool start) {
  if (a == GridAxis::Columns) return start ? s.inlineStart : s.inlineEnd;
  return start ? s.blockStart : s.blockEnd;
}

LayoutUnit sumAlong(const BoxStrut& s, GridAxis a) { return a == GridAxis::Columns ? s.inlineSum() : s.blockSum(); }

// CSS Sizing 4 §4.1: the border-box inline size from a border-box block size, with the `aspect-ratio` of a non-replaced box.
LayoutUnit inlineFromRatio(const style::ComputedStyle& s, LayoutUnit blockSize, const BoxStrut& bp) {
  const style::AspectRatio a = style::aspectRatioOf(s);
  if (!a.hasRatio || a.ratio() <= 0) return bp.inlineSum();
  const double ratio = s.isHorizontalWritingMode() ? a.ratio() : 1 / a.ratio();
  if (s.boxSizing() == style::EBoxSizing::BorderBox) return gfx::layoutMax(LayoutUnit(blockSize.toDouble() * ratio), bp.inlineSum());
  return LayoutUnit((blockSize - bp.blockSum()).clampNegativeToZero().toDouble() * ratio) + bp.inlineSum();
}

}  // namespace

GridAxisDirection gridAxisDirection(WritingDirectionMode wd, GridAxis a) {
  if (a == GridAxis::Columns) return wd.isHorizontal() ? GridAxisDirection{true, !wd.isLtr()} : GridAxisDirection{false, wd.isInlineReversedPhysically()};
  return wd.isHorizontal() ? GridAxisDirection{false, false} : GridAxisDirection{true, wd.isFlippedBlocks()};
}

bool canBeSubgrid(const LayoutBox& box) {
  if (box.formattingContextKind() != FormattingContextKind::Grid || box.isOutOfFlowPositioned()) return false;
  return !style::containFlags(box.style()).layout && !isSizeContainer(box.style());
}

GridAxis GridNode::axisForParentAxis(GridAxis parentAxis) const {
  const GridAxisDirection p = gridAxisDirection(parent_->wd_, parentAxis);
  return gridAxisDirection(wd_, GridAxis::Columns).horizontal == p.horizontal ? GridAxis::Columns : GridAxis::Rows;
}

GridAxis GridNode::parentAxisFor(GridAxis own) const {
  const GridAxisDirection d = gridAxisDirection(wd_, own);
  return gridAxisDirection(parent_->wd_, GridAxis::Columns).horizontal == d.horizontal ? GridAxis::Columns : GridAxis::Rows;
}

bool GridNode::isReversedAgainstParent(GridAxis own) const {
  return gridAxisDirection(wd_, own).reversed != gridAxisDirection(parent_->wd_, parentAxisFor(own)).reversed;
}

BoxStrut GridNode::itemMargins(const GridItem& item, LayoutUnit inlineBase) const {
  return computeMarginsInContainer(*item.style, inlineBase.clampIndefiniteToZero(), wd_);
}

// §9: the margin, border and padding of a subgrid at the edges of the tracks it shares.
LayoutUnit GridNode::subgridStartEdge(GridAxis own) const {
  const GridAxis p = parentAxisFor(own);
  const BoxStrut margins = parent_->itemMargins(*parentItem_, parent_->spanSize(GridAxis::Columns, parentItem_->area.columns));
  return along(margins, p, !isReversedAgainstParent(own)) + bspStart(own);
}

LayoutUnit GridNode::subgridEndEdge(GridAxis own) const {
  const GridAxis p = parentAxisFor(own);
  const BoxStrut margins = parent_->itemMargins(*parentItem_, parent_->spanSize(GridAxis::Columns, parentItem_->area.columns));
  return along(margins, p, isReversedAgainstParent(own)) + along(m_.bsp, own, false);
}

LayoutUnit GridNode::spanSize(GridAxis a, const GridSpan& span) const { return spanSizeIn(axis(a), span); }

LogicalSize GridNode::areaSize(const GridItem& item) const {
  return {spanSize(GridAxis::Columns, item.area.columns), spanSize(GridAxis::Rows, item.area.rows)};
}

LogicalSize GridNode::finalAreaSize(const GridItem& item) const {
  const LogicalSize area = areaSize(item);
  return {area.inlineSize.clampIndefiniteToZero(), area.blockSize.clampIndefiniteToZero()};
}

// §11.2-§11.4 and §6.2: what its alignment properties and auto margins say about an item in each axis. Chrome's rules: a
// `normal` box stretches (implicitly: an aspect ratio still counts), auto margins take precedence and are safe.
void GridNode::initItem(GridItem& item) {
  const style::ComputedStyle& s = *item.style;
  item.wd = WritingDirectionMode(s.writingDirection());
  item.parallel = item.wd.isHorizontal() == wd_.isHorizontal();
  item.hasRatio = BlockNode(item.box).hasAspectRatio();
  if (canBeSubgrid(*item.box)) {
    for (GridAxis own : {GridAxis::Columns, GridAxis::Rows}) {
      const GridAxisDirection d = gridAxisDirection(item.wd, own);
      const bool sameLine = gridAxisDirection(wd_, GridAxis::Columns).horizontal == d.horizontal;
      const GridAxis mine = sameLine ? GridAxis::Columns : GridAxis::Rows;
      const style::GridTrackList& list = own == GridAxis::Columns ? s.gridTemplateColumns() : s.gridTemplateRows();
      if (list.subgrid) item.subgridded[axisIndex(mine)] = true;
    }
  }
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
    const size_t index = axisIndex(a);
    style::SelfAlignment alignment = a == GridAxis::Columns ? s.justifySelf() : s.alignSelf();
    if (alignment.isAuto()) alignment = a == GridAxis::Columns ? style().justifyItems() : style().alignItems();
    item.safe[index] = alignment.overflow == style::OverflowAlignment::Safe;
    item.autoBehavior[index] = AutoSizeBehavior::FitContent;
    const GridAxisDirection d = gridAxisDirection(wd_, a);
    const bool startAuto = isMarginAuto(s, d, true), endAuto = isMarginAuto(s, d, false);
    if (startAuto || endAuto) {
      item.safe[index] = true;
      item.edge[index] = startAuto && endAuto ? GridAxisEdge::Center : startAuto ? GridAxisEdge::End : GridAxisEdge::Start;
      continue;
    }
    using P = style::ItemPosition;
    switch (alignment.position) {
      case P::SelfStart: case P::SelfEnd: {
        const GridAxisDirection own = gridAxisDirection(item.wd, gridAxisDirection(item.wd, GridAxis::Columns).horizontal == d.horizontal
                                                                     ? GridAxis::Columns : GridAxis::Rows);
        const bool sameDirection = own.reversed == d.reversed;
        item.edge[index] = (alignment.position == P::SelfStart) == sameDirection ? GridAxisEdge::Start : GridAxisEdge::End;
        break;
      }
      case P::Center: case P::AnchorCenter: item.edge[index] = GridAxisEdge::Center; break;
      case P::Start: case P::FlexStart: item.edge[index] = GridAxisEdge::Start; break;
      case P::End: case P::FlexEnd: item.edge[index] = GridAxisEdge::End; break;
      case P::Stretch:
        item.edge[index] = GridAxisEdge::Start;
        item.autoBehavior[index] = AutoSizeBehavior::StretchExplicit;
        break;
      case P::Left: item.edge[index] = wd_.isLtr() ? GridAxisEdge::Start : GridAxisEdge::End; break;
      case P::Right: item.edge[index] = wd_.isLtr() ? GridAxisEdge::End : GridAxisEdge::Start; break;
      case P::Baseline: case P::LastBaseline: {
        item.edge[index] = GridAxisEdge::Baseline;
        item.lastBaseline[index] = alignment.position == P::LastBaseline;
        // Box Alignment 3 §9.1: which side's baseline-sharing group: by the direction its baseline is read in.
        const WritingMode mode = baselineModeOf(item, a);
        const bool reversed = gridAxisDirection(WritingDirectionMode(mode, TextDirection::Ltr), GridAxis::Rows).reversed != d.reversed;
        item.majorBaseline[index] = item.lastBaseline[index] == reversed;
        break;
      }
      default:  // normal, legacy
        item.edge[index] = GridAxisEdge::Start;
        item.autoBehavior[index] = AutoSizeBehavior::StretchImplicit;
        break;
    }
  }
  // §9.2: in a subgridded axis an item is no item, what is in its tracks is aligned, not it; it fills its area.
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
    if (!item.isSubgriddedIn(a)) continue;
    item.edge[axisIndex(a)] = GridAxisEdge::Start;
    item.autoBehavior[axisIndex(a)] = AutoSizeBehavior::StretchExplicit;
  }
}

// Blink's DetermineBaselineWritingMode: an item has real baselines only along its own block axis. Along the other axis it gets
// a synthesized one, as if it were in this writing mode (so in an LTR grid, justify-self: baseline is at the item's start).
WritingMode GridNode::baselineModeOf(const GridItem& item, GridAxis a) const {
  if ((a == GridAxis::Rows) == item.parallel) return item.wd.mode;
  if (a == GridAxis::Rows) return wd_.mode;
  if (!wd_.isHorizontal()) return WritingMode::HorizontalTb;
  return wd_.isLtr() ? WritingMode::VerticalLr : WritingMode::VerticalRl;
}

// Box Alignment 3 §9.1: a box without a baseline has one at its under edge, or its middle on the central baseline.
LayoutUnit GridNode::synthesizedBaseline(WritingDirectionMode wd, LayoutUnit size) const {
  if (fontBaselineOf(style()) == FontBaseline::Central) return size / 2;
  return wd.isFlippedLines() ? LayoutUnit() : size;
}

// Box Alignment 3 §9: where an item's baseline is in axis `a`, from the start of its margin box and from the end.
GridNode::ItemBaseline GridNode::baselineOf(const GridItem& item, GridAxis a, const PhysicalBoxFragment& fragment, const BoxStrut& margins) const {
  const LogicalSize logical = toLogicalSize(fragment.size(), wd_.mode);
  const LayoutUnit size = a == GridAxis::Columns ? logical.inlineSize : logical.blockSize;
  const WritingMode mode = baselineModeOf(item, a);
  const WritingDirectionMode modeWd(mode, TextDirection::Ltr);
  const bool reversed = gridAxisDirection(modeWd, GridAxis::Rows).reversed != gridAxisDirection(wd_, a).reversed;
  const size_t index = axisIndex(a);
  std::optional<LayoutUnit> real;
  if (mode == item.wd.mode) real = item.lastBaseline[index] ? fragment.lastBaseline() : fragment.firstBaseline();
  const LayoutUnit fromModeStart = real ? *real : synthesizedBaseline(modeWd, size);
  const LayoutUnit distance = reversed ? size - fromModeStart : fromModeStart;
  return {along(margins, a, true) + distance, size - distance + along(margins, a, false), item.majorBaseline[index]};
}

GridNode::ItemBaseline GridNode::measuredBaseline(GridSizingItem& si, bool isFinal) {
  RefPtr<const LayoutResult> result;
  if (isFinal) {
    syncSubgridCache(*si.item, m_.space->cacheSlot());
    result = BlockNode(si.item->box).layout(layoutSpace(*si.item, finalAreaSize(*si.item)));
  } else {
    result = measureItem(si);
  }
  const BoxStrut margins = itemMargins(*si.item, !isFinal && si.ownerAxis == GridAxis::Columns ? LayoutUnit() : spanSize(GridAxis::Columns, si.item->area.columns));
  ItemBaseline b = baselineOf(*si.item, si.ownerAxis, result->fragment(), margins);
  if (si.isReversed) {
    std::swap(b.ascent, b.descent);
    b.major = !b.major;
  }
  b.ascent += si.extraStart;
  b.descent += si.extraEnd;
  return b;
}

// --- Constraint spaces -----------------------------------------------------------------------------------------------------

ConstraintSpace GridNode::itemSpace(const GridItem& item, CacheSlot slot, LogicalSize area, LogicalSize fixed,
                                    std::optional<LayoutUnit> fragmentainerOffset) const {
  ConstraintSpaceBuilder b(*m_.space, item.wd, true);
  b.setCacheSlot(slot);
  b.setIsPaintedAtomically(true);
  // CSS Fragmentation 3 §2: measuring and sizing the tracks take the grid as unfragmented (§13); only the items of a fragment
  // are laid out in the fragmentainer, from where they are in it.
  if (fragmentainerOffset) {
    b.setFragmentainerOffset(*fragmentainerOffset);
  } else {
    b.setFragmentationType(FragmentationType::None);
    b.setFragmentainerBlockSize(kIndefiniteSize);
  }
  const style::ComputedStyle& s = *item.style;
  const BoxStrut margins = itemMargins(item, area.inlineSize);
  // §9: a subgrid's size in a subgridded axis is its area less its margins, at least its own borders and padding.
  if (item.subgrid) {
    const BoxStrut bp = item.box->borderWidths().toLogical(wd_) + computePhysicalPadding(s, area.inlineSize.clampIndefiniteToZero()).toLogical(wd_);
    if (item.isSubgriddedIn(GridAxis::Columns) && area.inlineSize != kIndefiniteSize)
      fixed.inlineSize = gfx::layoutMax((area.inlineSize - margins.inlineSum()).clampNegativeToZero(), bp.inlineSum());
    if (item.isSubgriddedIn(GridAxis::Rows) && area.blockSize != kIndefiniteSize)
      fixed.blockSize = gfx::layoutMax((area.blockSize - margins.blockSum()).clampNegativeToZero(), bp.blockSum());
  }
  AutoSizeBehavior inlineAuto = item.autoBehavior[item.parallel ? 0 : 1], blockAuto = item.autoBehavior[item.parallel ? 1 : 0];
  LayoutUnit& ownFixedInline = item.parallel ? fixed.inlineSize : fixed.blockSize;
  LayoutUnit& ownFixedBlock = item.parallel ? fixed.blockSize : fixed.inlineSize;
  const LayoutUnit ownAreaInline = item.parallel ? area.inlineSize : area.blockSize, ownAreaBlock = item.parallel ? area.blockSize : area.inlineSize;
  // CSS Sizing 3 §5.1: a percentage of an indefinite size behaves as auto.
  const auto behavesAuto = [](const style::Length& l, LayoutUnit base) { return l.isAuto() || (l.hasPercent() && base == kIndefiniteSize); };
  const bool autoInline = behavesAuto(logicalWidthLength(s, LengthKind::Main), ownAreaInline);
  const bool autoBlock = behavesAuto(logicalHeightLength(s, LengthKind::Main), ownAreaBlock);
  const LayoutUnit marginsInline = sumAlong(margins, item.parallel ? GridAxis::Columns : GridAxis::Rows);
  const LayoutUnit marginsBlock = sumAlong(margins, item.parallel ? GridAxis::Rows : GridAxis::Columns);
  if (item.box->isReplaced() && autoInline && autoBlock) {
    // §11.3: only explicit `stretch` stretches a replaced box; the other side goes by the natural ratio, if it has one.
    const bool stretchInline = inlineAuto == AutoSizeBehavior::StretchExplicit && ownAreaInline != kIndefiniteSize;
    const bool stretchBlock = blockAuto == AutoSizeBehavior::StretchExplicit && ownAreaBlock != kIndefiniteSize;
    const gfx::IntrinsicSize natural = static_cast<const LayoutReplaced*>(item.box)->intrinsicSize();
    std::optional<double> ratio;
    if (natural.aspectRatio && *natural.aspectRatio > 0) ratio = static_cast<double>(*natural.aspectRatio);
    else if (natural.width && natural.height && *natural.width > 0 && *natural.height > 0) ratio = static_cast<double>(*natural.width) / *natural.height;
    if (ratio && !item.wd.isHorizontal()) ratio = 1 / *ratio;
    if (stretchInline) ownFixedInline = (ownAreaInline - marginsInline).clampNegativeToZero();
    if (stretchBlock) ownFixedBlock = (ownAreaBlock - marginsBlock).clampNegativeToZero();
    if (ratio && stretchInline && !stretchBlock) ownFixedBlock = LayoutUnit(ownFixedInline.toDouble() / *ratio);
    if (ratio && stretchBlock && !stretchInline) ownFixedInline = LayoutUnit(ownFixedBlock.toDouble() * *ratio);
  } else if (item.hasRatio && !item.subgrid) {
    // CSS Grid 2 §11.3, CSS Sizing 4 §4.1, as Chrome resolves it for a box with an aspect ratio and auto sizes: in the block
    // axis `normal` stretches only when the inline axis has no stretch of its own; the other side comes from the ratio.
    if (autoInline && autoBlock && !item.box->isReplaced()) {
      const bool blockFirst = blockAuto == AutoSizeBehavior::StretchExplicit ? inlineAuto != AutoSizeBehavior::StretchExplicit
                                                                             : blockAuto == AutoSizeBehavior::StretchImplicit && inlineAuto == AutoSizeBehavior::FitContent;
      if (blockFirst && ownAreaBlock != kIndefiniteSize) {
        const BoxStrut bp = item.box->borderWidths().toLogical(item.wd) +
                            computePhysicalPadding(s, area.inlineSize.clampIndefiniteToZero()).toLogical(item.wd);
        ownFixedBlock = gfx::layoutMax((ownAreaBlock - marginsBlock).clampNegativeToZero(), bp.blockSum());
        ownFixedInline = inlineFromRatio(s, ownFixedBlock, bp);
        // CSS Sizing 4 §5.1: the automatic minimum size of a box with a ratio is its min-content size, unless it scrolls.
        if (logicalWidthLength(s, LengthKind::Min).isAuto() && !isScrollContainerAfterPropagation(*item.box)) {
          ConstraintSpaceBuilder forContent(*m_.space, item.wd, true);
          forContent.setAvailableSize({kIndefiniteSize, kIndefiniteSize});
          forContent.setPercentageResolutionSize({kIndefiniteSize, kIndefiniteSize});
          ownFixedInline = gfx::layoutMax(ownFixedInline, BlockNode(item.box).computeIntrinsicSizes(MinMaxSizesType::Content, forContent.toConstraintSpace()).sizes.minSize);
        }
      } else if (blockAuto == AutoSizeBehavior::StretchImplicit) {
        blockAuto = AutoSizeBehavior::FitContent;
      }
    } else if (autoInline) {
      if (inlineAuto == AutoSizeBehavior::StretchImplicit) inlineAuto = AutoSizeBehavior::FitContent;
      else if (inlineAuto == AutoSizeBehavior::StretchExplicit && ownAreaInline != kIndefiniteSize && !item.box->isReplaced())
        ownFixedInline = (ownAreaInline - marginsInline).clampNegativeToZero();
    } else if (autoBlock && blockAuto == AutoSizeBehavior::StretchImplicit) {
      blockAuto = AutoSizeBehavior::FitContent;
    }
  }
  LogicalSize availableSize = area;
  if (fixed.inlineSize != kIndefiniteSize) {
    availableSize.inlineSize = fixed.inlineSize;
    b.setIsFixedInlineSize(true);
  }
  if (fixed.blockSize != kIndefiniteSize) {
    availableSize.blockSize = fixed.blockSize;
    b.setIsFixedBlockSize(true);
  }
  b.setAvailableSize(availableSize);
  b.setPercentageResolutionSize(area);
  b.setReplacedPercentageResolutionBlockSize(item.parallel ? area.blockSize : area.inlineSize);
  b.setInlineAutoBehavior(inlineAuto);
  b.setBlockAutoBehavior(blockAuto);
  return b.toConstraintSpace();
}

// §12.5: an item is measured with nothing known of the axis being sized, and what is known of the other.
ConstraintSpace GridNode::measureSpace(const GridItem& item, GridAxis a, std::optional<LayoutUnit> fixedInline) const {
  LogicalSize area = areaSize(item);
  if (a == GridAxis::Columns) area.inlineSize = kIndefiniteSize;
  else area.blockSize = kIndefiniteSize;
  LogicalSize fixed{kIndefiniteSize, kIndefiniteSize};
  if (fixedInline) (item.parallel ? fixed.inlineSize : fixed.blockSize) = *fixedInline;
  return itemSpace(item, CacheSlot::Measure, area, fixed);
}

ConstraintSpace GridNode::layoutSpace(const GridItem& item, LogicalSize area) const {
  return itemSpace(item, m_.space->cacheSlot(), area, {kIndefiniteSize, kIndefiniteSize});
}

// §9: when the parent's tracks have changed, what a subgrid made of them has too, whatever its space says. Only the result about
// to be asked for goes: a measuring pass must not touch what the fragment tree still holds.
void GridNode::syncSubgridCache(GridItem& item, CacheSlot slot) {
  GridNode* subgrid = item.subgrid;
  if (!subgrid) return;
  std::vector<LayoutUnit> geometry;
  for (GridAxis own : {GridAxis::Columns, GridAxis::Rows}) {
    const GridAxisState& st = subgrid->axis(own);
    if (!st.isSubgridded()) continue;
    subgrid->deriveGeometryFromParent(own);
    geometry.insert(geometry.end(), st.offsets.begin(), st.offsets.end());
    geometry.insert(geometry.end(), st.sizes.begin(), st.sizes.end());
  }
  GridBoxData* data = subgrid->boxData_;
  std::vector<LayoutUnit>& last = slot == CacheSlot::Measure ? data->lastMeasureGeometry : data->lastGeometry;
  if (last == geometry) return;
  last = std::move(geometry);
  if (slot == CacheSlot::Measure) item.box->setCachedMeasureResult(nullptr);
  else item.box->clearLayoutResults();
}

// --- §12.5 contributions --------------------------------------------------------------------------------------------------

void GridNode::appendSizingItems(GridAxis a, const GridAxisState& sizing, int offset, bool reversed, LayoutUnit startExtra, LayoutUnit endExtra,
                                 std::vector<GridSizingItem>& out) {
  const GridAxisState& st = axis(a);
  const int n = st.trackCount;
  // §9: a gap difference with the parent is half on each side of a line inside the subgrid.
  const LayoutUnit halfDelta = st.isSubgridded() ? (st.gutter - parent_->axis(parentAxisFor(a)).gutter) / 2 : LayoutUnit();
  for (GridItem& item : items_) {
    const GridSpan own = item.span(a);
    const GridSpan mapped = reversed ? GridSpan{offset + n - own.end, offset + n - own.start} : GridSpan{offset + own.start, offset + own.end};
    const LayoutUnit itemStart = own.start == 0 ? startExtra : halfDelta, itemEnd = own.end == n ? endExtra : halfDelta;
    if (item.isSubgriddedIn(a)) {
      GridNode& subgrid = *item.subgrid;
      const GridAxis childAxis = subgrid.axisForParentAxis(a);
      const bool childReversed = subgrid.isReversedAgainstParent(childAxis);
      const LayoutUnit edgeStart = subgrid.subgridStartEdge(childAxis) + (childReversed ? itemEnd : itemStart);
      const LayoutUnit edgeEnd = subgrid.subgridEndEdge(childAxis) + (childReversed ? itemStart : itemEnd);
      subgrid.appendSizingItems(childAxis, sizing, mapped.start, reversed != childReversed, edgeStart, edgeEnd, out);
      // §9: the edges of a subgrid make room for its margin, border and padding also where no item is. Chrome has one
      // hypothetical item in each edge track for that, of that size; the spec's takes its span and sizes from what is next to it.
      GridSizingItem startEdge, endEdge;
      startEdge.owner = endEdge.owner = this;
      startEdge.sizing = endEdge.sizing = &sizing;
      startEdge.ownerAxis = endEdge.ownerAxis = a;
      startEdge.span = GridSpan{mapped.start, mapped.start + 1};
      endEdge.span = GridSpan{mapped.end - 1, mapped.end};
      startEdge.extraStart = reversed != childReversed ? edgeEnd : edgeStart;
      endEdge.extraEnd = reversed != childReversed ? edgeStart : edgeEnd;
      if (mapped.size() == 1) {
        startEdge.extraEnd = endEdge.extraEnd;
        out.push_back(std::move(startEdge));
      } else {
        out.push_back(std::move(startEdge));
        out.push_back(std::move(endEdge));
      }
      continue;
    }
    GridSizingItem si;
    si.owner = this;
    si.item = &item;
    si.ownerAxis = a;
    si.span = mapped;
    si.extraStart = reversed ? itemEnd : itemStart;
    si.extraEnd = reversed ? itemStart : itemEnd;
    si.isReversed = reversed;
    si.sizing = &sizing;
    out.push_back(std::move(si));
  }
}

std::vector<GridSizingItem> GridNode::collectSizingItems(GridAxis a) {
  std::vector<GridSizingItem> out;
  out.reserve(items_.size());
  appendSizingItems(a, axis(a), 0, false, LayoutUnit(), LayoutUnit(), out);
  const std::vector<GridTrack>& tracks = axis(a).tracks;
  for (GridSizingItem& si : out) {
    for (int i = si.span.start; i < si.span.end && i < static_cast<int>(tracks.size()); ++i) {
      const GridTrack& t = tracks[i];
      si.spansAutoMin = si.spansAutoMin || t.hasAutoMin();
      si.spansFlex = si.spansFlex || t.hasFlexMax();
      si.spansIntrinsic = si.spansIntrinsic || t.hasIntrinsicMin() || t.hasIntrinsicMax();
    }
  }
  return out;
}

MinMaxSizes GridNode::itemInlineSizes(GridSizingItem& si) {
  if (si.inlineSizes) return *si.inlineSizes;
  GridItem& item = *si.item;
  const LayoutUnit crossArea = si.ownerAxis == GridAxis::Columns ? spanSize(GridAxis::Rows, item.area.rows) : spanSize(GridAxis::Columns, item.area.columns);
  if (item.inlineSizes && item.inlineSizesCrossArea == crossArea) {
    if (item.inlineSizes->dependsOnBlockConstraints) {
      dependsOnBlockConstraints_ = true;
      if (si.ownerAxis == GridAxis::Columns) si.dependsOnRows = true;
    }
    si.inlineSizes = item.inlineSizes->sizes;
    return item.inlineSizes->sizes;
  }
  const ConstraintSpace space = measureSpace(item, si.ownerAxis, std::nullopt);
  const BlockNode node(item.box);
  MinMaxSizesResult result;
  const AutoSizeBehavior blockBehavior = item.autoBehavior[item.parallel ? 1 : 0];
  const style::Length& mainInline = logicalWidthLength(*item.style, LengthKind::Main);
  if (item.hasRatio && !item.box->isReplaced() && !item.subgrid && blockBehavior != AutoSizeBehavior::FitContent &&
      (mainInline.isAuto() || mainInline.hasPercent()) && logicalHeightLength(*item.style, LengthKind::Main).isAuto()) {
    // CSS Sizing 4 §4.1: an item that may stretch in its block axis goes by the ratio from a block size that is known. Until the
    // rows are known its content counts; §12.1 measures it again then.
    result.dependsOnBlockConstraints = true;
    const LayoutUnit area = item.parallel ? spanSize(GridAxis::Rows, item.area.rows) : spanSize(GridAxis::Columns, item.area.columns);
    if (area != kIndefiniteSize) {
      const BoxStrut bp = computeBorders(space, node) + computePadding(space, *item.style);
      const BoxStrut margins = itemMargins(item, LayoutUnit());
      const LayoutUnit block = gfx::layoutMax((area - sumAlong(margins, item.parallel ? GridAxis::Rows : GridAxis::Columns)).clampNegativeToZero(), bp.blockSum());
      const MinMaxSizes limits = computeMinMaxInlineSizes(space, node, bp);
      const LayoutUnit size = gfx::layoutMax(limits.minSize, gfx::layoutMin(inlineFromRatio(*item.style, block, bp), limits.maxSize));
      result.sizes = {size, size};
    } else {
      result = node.computeMinMaxSizes(item.wd.mode, MinMaxSizesType::Content, space);
      result.dependsOnBlockConstraints = true;
    }
  } else if (space.isFixedInlineSize() && space.availableSize().inlineSize != kIndefiniteSize) {
    // CSS Sizing 4 §4.1: the block size is stretched and the ratio makes the inline size of it (see itemSpace).
    result.sizes = {space.availableSize().inlineSize, space.availableSize().inlineSize};
    result.dependsOnBlockConstraints = true;
  } else {
    result = node.computeMinMaxSizes(item.wd.mode, MinMaxSizesType::Content, space);
  }
  if (result.dependsOnBlockConstraints) {
    dependsOnBlockConstraints_ = true;
    if (si.ownerAxis == GridAxis::Columns) si.dependsOnRows = true;
  }
  si.inlineSizes = result.sizes;
  item.inlineSizes = result;
  item.inlineSizesCrossArea = crossArea;
  return result.sizes;
}

RefPtr<const LayoutResult> GridNode::measureItem(GridSizingItem& si) {
  GridItem& item = *si.item;
  syncSubgridCache(item, CacheSlot::Measure);
  const ConstraintSpace space = measureSpace(item, si.ownerAxis, std::nullopt);
  const BlockNode node(item.box);
  if (space.availableSize().inlineSize == kIndefiniteSize) {
    // §12.5 and CSS Writing Modes 4 §7.3 as Chrome has them: an orthogonal item with nothing known of its inline axis is
    // given its max-content size there.
    return node.layout(measureSpace(item, si.ownerAxis, itemInlineSizes(si).maxSize));
  }
  return node.layout(space);
}

// The size of an item in its block axis, for the contribution in the axis being sized. A baseline-aligned item counts with its
// shim (§12.5 step 1): the room baseline alignment makes it take in the track.
LayoutUnit GridNode::itemBlockSize(GridSizingItem& si) {
  if (si.blockSize) return *si.blockSize;
  GridItem& item = *si.item;
  const RefPtr<const LayoutResult> result = measureItem(si);
  const PhysicalBoxFragment& fragment = result->fragment();
  LayoutUnit size = toLogicalSize(fragment.size(), item.wd.mode).blockSize;
  const GridAxis a = si.ownerAxis;
  // §12.1 step 3: the size in the inline axis of the grid of an orthogonal item goes by the rows, not known in the first pass.
  if (a == GridAxis::Columns && spanSize(GridAxis::Rows, item.area.rows) == kIndefiniteSize) si.dependsOnRows = true;
  if (item.isBaselineAligned(a) && si.sizing && static_cast<int>(si.sizing->majorBaselines.size()) == si.sizing->trackCount) {
    ItemBaseline own = measuredBaseline(si);
    if (own.major) {
      const LayoutUnit group = si.sizing->majorBaselines[si.span.start].ascent;
      if (group != LayoutUnit::min()) size += (group - own.ascent).clampNegativeToZero();
    } else {
      const LayoutUnit group = si.sizing->minorBaselines[si.span.end - 1].descent;
      if (group != LayoutUnit::min()) size += (group - own.descent).clampNegativeToZero();
    }
  }
  si.blockSize = size;
  return size;
}

// §12.5 and §6.6: the outer size an item needs in the axis being sized, by kind of contribution. Under min- and max-content
// constraints Chrome takes these same contributions, not the spec's limited ones: only the free space differs (§12.2).
LayoutUnit GridNode::contribution(GridSizingItem& si, GridContribution type, GridSizingConstraint, const GridAxisState& sizing) {
  if (!si.item) return si.extraSum();  // the edge of a subgrid
  GridItem& item = *si.item;
  const GridAxis a = si.ownerAxis;
  const bool forColumns = a == GridAxis::Columns;
  // Whether the axis being sized is the item's inline axis.
  const bool isInlineAxis = forColumns == item.parallel;
  const style::ComputedStyle& s = *item.style;
  const LayoutUnit marginBase = forColumns ? LayoutUnit() : spanSize(GridAxis::Columns, item.area.columns);
  const LayoutUnit marginSum = sumAlong(itemMargins(item, marginBase), a);
  LayoutUnit size;
  switch (type) {
    case GridContribution::IntrinsicMinimums: {
      const style::Length& main = isInlineAxis ? logicalWidthLength(s, LengthKind::Main) : logicalHeightLength(s, LengthKind::Main);
      const style::Length& min = isInlineAxis ? logicalWidthLength(s, LengthKind::Min) : logicalHeightLength(s, LengthKind::Min);
      if (!behavesAsAutoForMinimum(main)) {
        // A definite preferred size or an intrinsic keyword is the size, with no special minimum.
        size = !isInlineAxis ? itemBlockSize(si) : main.type() == style::Length::Type::MaxContent ? itemInlineSizes(si).maxSize : itemInlineSizes(si).minSize;
        break;
      }
      const ConstraintSpace space = measureSpace(item, a, std::nullopt);
      const BlockNode node(item.box);
      const BoxStrut bp = computeBorders(space, node) + computePadding(space, s);
      // §6.6: the automatic minimum size is the content-based minimum only if it is no scroll container, spans a track with an
      // auto minimum, and when it spans more than one, none of them flexible.
      if (!min.isAuto() || isScrollContainerAfterPropagation(*item.box) || !si.spansAutoMin || (si.spansFlex && si.span.size() > 1)) {
        if (isInlineAxis) {
          const auto intrinsic = [&]() { return node.computeIntrinsicSizes(MinMaxSizesType::Content, space); };
          size = resolveInlineLength(space, s, bp, intrinsic, min, LengthKind::Min);
        } else {
          size = resolveBlockLength(space, s, bp, min, kIndefiniteSize, LengthKind::Min);
        }
        break;
      }
      size = isInlineAxis ? itemInlineSizes(si).minSize : itemBlockSize(si);
      // §6.6: no more than what fits a grid area of a fixed size.
      const LayoutUnit definite = spanSizeIn(sizing, si.span);
      if (definite != kIndefiniteSize) {
        const LayoutUnit fit = (definite - marginSum - si.extraSum()).clampNegativeToZero();
        size = gfx::layoutMin(size, gfx::layoutMax(fit, isInlineAxis ? bp.inlineSum() : bp.blockSum()));
      }
      break;
    }
    case GridContribution::ContentBasedMinimums: case GridContribution::IntrinsicMaximums:
      size = isInlineAxis ? itemInlineSizes(si).minSize : itemBlockSize(si);
      break;
    default:
      size = isInlineAxis ? itemInlineSizes(si).maxSize : itemBlockSize(si);
      break;
  }
  return size + marginSum + si.extraSum();
}

}  // namespace web::layout
