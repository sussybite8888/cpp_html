// CSS Grid 2 §13 fragmenting grid layout, with CSS Fragmentation 3 and Box Alignment 3 §8.1, as Chrome lays grids out in a
// fragmentation context (Blink's GridLayoutAlgorithm with its break token data). The tracks are sized as for the unfragmented
// grid (§13: "the grid container is laid out as if unfragmented" for sizing), then each fragment takes the rows that start in
// it, as a block would its children:
//   * a row that starts past the end of the fragmentainer goes in a later one; a gap next to the break is cut off (§8.1), so
//     a row after one is at the top of the next fragmentainer;
//   * a forced break before or after an item is one between its rows (§13, Fragmentation 3 §3.1);
//   * a monolithic item, or one that avoids breaks inside, that does not fit takes its row to the next fragmentainer, unless
//     the row is the first of the fragment; there the fragment grows to hold it (Fragmentation 3 §4.4);
//   * other items are laid out in the fragmentation context from where they are, and go on in the next fragment from its top
//     when they break (their break tokens are the child tokens of the grid's);
//   * the block size of the grid is its size with what the breaks moved, and the block-end border and padding are not split
//     (a break goes before them when the content ends in a fragmentainer).
// Deliberate simplifications, against Chrome: an item that spans rows across a pushed row keeps its unfragmented area size;
// subgrids are monolithic; out-of-flow children whose static position is used go in the first fragment, those placed in a
// grid area in the fragment their first row is in. Something has to drive fragmentainers for any of this to happen on a page
// (layout-multicol-fragmentation); BlockNode::layout keeps the results per fragment index. Owned by layout-grid.
#include <algorithm>
#include <unordered_map>

#include "layout/fragmentation/fragmentation_utils.h"
#include "layout/grid/grid_node.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

// CSS Fragmentation 3 §3.1: whether a break value forces a break in this kind of fragmentation context.
bool isForcedBreak(style::EBreak value, FragmentationType type) {
  using B = style::EBreak;
  switch (value) {
    case B::Always: case B::All: return true;
    case B::Column: return type == FragmentationType::Columns;
    case B::Page: case B::Left: case B::Right: case B::Recto: case B::Verso: return type == FragmentationType::Pages;
    default: return false;
  }
}

bool avoidsBreakInside(style::EBreak value, FragmentationType type) {
  using B = style::EBreak;
  return value == B::Avoid || (value == B::AvoidColumn && type == FragmentationType::Columns) ||
         (value == B::AvoidPage && type == FragmentationType::Pages);
}

// CSS Fragmentation 3 §4.4 as Chrome has it: replaced boxes, scroll containers and orthogonal flows do not break.
bool isMonolithic(const GridItem& item) {
  return item.box->isReplaced() || isScrollContainerAfterPropagation(*item.box) || !item.parallel || item.subgrid;
}

constexpr size_t kMaxResumes = 16;

// What track sizing made of an axis, without what the grid's style and placement say (those are built for every fragment).
void copyGeometry(GridAxisState& to, const GridAxisState& from) {
  to.gutter = from.gutter;
  to.tracks = from.tracks;
  to.offsets = from.offsets;
  to.sizes = from.sizes;
  to.endOffset = from.endOffset;
  to.fullGutter = from.fullGutter;
  to.lastIndefinite = from.lastIndefinite;
  to.majorBaselines = from.majorBaselines;
  to.minorBaselines = from.minorBaselines;
  to.hasBaselineItems = from.hasBaselineItems;
}

}  // namespace

void GridNode::storeFragmentGeometry(LayoutUnit intrinsicBlockSize) {
  GridBoxData::FragmentGeometry& g = boxData_->fragmentGeometry.emplace();
  g.generation = ++boxData_->fragmentGeneration;
  g.available = m_.space->availableSize();
  g.percentage = m_.space->percentageResolutionSize();
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) copyGeometry(g.axes[axisIndex(a)], axis(a));
  g.contentAvailable = m_.available;
  g.minAvailable = m_.minAvailable;
  g.maxAvailable = m_.maxAvailable;
  g.intrinsicBlockSize = intrinsicBlockSize;
  g.blockSize = blockSize_;
  geometryGeneration_ = g.generation;
}

// A fragment after the first goes by the tracks of the first when its token comes from that layout and nothing that sizing
// depends on has changed. Subgrids size their own tracks along with the parent's, so a grid with any sizes them again.
bool GridNode::restoreFragmentGeometry(const BlockBreakToken* token, LayoutUnit* intrinsicBlockSize) {
  const std::optional<GridBoxData::FragmentGeometry>& g = boxData_->fragmentGeometry;
  if (!token || !g || !subgrids_.empty() || box()->selfOrDescendantNeedsLayout()) return false;
  const std::vector<GridBoxData::Resume>& resumes = boxData_->resumes;
  const auto found = std::find_if(resumes.begin(), resumes.end(), [&](const GridBoxData::Resume& r) { return r.token.get() == token; });
  if (found == resumes.end() || found->generation != g->generation) return false;
  if (!(g->available == m_.space->availableSize()) || !(g->percentage == m_.space->percentageResolutionSize())) return false;
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
    if (static_cast<int>(g->axes[axisIndex(a)].tracks.size()) != axis(a).trackCount) return false;
  }
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) copyGeometry(axis(a), g->axes[axisIndex(a)]);
  m_.available = g->contentAvailable;
  m_.minAvailable = g->minAvailable;
  m_.maxAvailable = g->maxAvailable;
  blockSize_ = g->blockSize;
  *intrinsicBlockSize = g->intrinsicBlockSize;
  geometryGeneration_ = g->generation;
  return true;
}

bool GridNode::fragments() const {
  const ConstraintSpace& space = *m_.space;
  if (parent_ || space.cacheSlot() != CacheSlot::Layout || !involvedInBlockFragmentation(space)) return false;
  if (space.fragmentainerBlockSize() < LayoutUnit()) return false;  // no fragmentainer size known
  return !isScrollContainerAfterPropagation(*box()) && !space.isOrthogonalWritingModeRoot();
}

// Where in the flow an item that is laid out as one piece ends, its row starting at `rowStart`.
LayoutUnit GridNode::monolithicEnd(GridItem& item, LayoutUnit rowStart) {
  const LogicalSize area = finalAreaSize(item);
  syncSubgridCache(item, m_.space->cacheSlot());
  const RefPtr<const LayoutResult> result = BlockNode(item.box).layout(layoutSpace(item, area));
  const PhysicalBoxFragment& fragment = result->fragment();
  const BoxStrut margins = itemMargins(item, area.inlineSize);
  return rowStart + itemOffsetInArea(item, GridAxis::Rows, area, fragment, margins) + toLogicalSize(fragment.size(), wd_.mode).blockSize;
}

void GridNode::planFragment(const BlockBreakToken* token) {
  GridFragmentPlan plan;
  const GridAxisState& rows = axis(GridAxis::Rows);
  const int count = rows.trackCount;
  if (token) {
    plan.index = token->sequenceNumber();
    plan.consumed = token->consumedBlockSize();
    plan.firstRow = count;
    const std::vector<GridBoxData::Resume>& resumes = boxData_->resumes;
    const auto found = std::find_if(resumes.begin(), resumes.end(), [&](const GridBoxData::Resume& r) { return r.token.get() == token; });
    plan.flowStart = plan.consumed;
    if (found != resumes.end()) {
      plan.firstRow = std::clamp(found->row, 0, count);
      plan.adjust = found->adjust;
      plan.flowStart = found->flowStart;
    } else {
      // A token this box did not make, or forgot: the rows from where the last fragment ended, as if no break had moved them.
      for (int i = 0; i < count; ++i) {
        if (rows.offsets[i] >= plan.consumed) {
          plan.firstRow = i;
          break;
        }
      }
    }
    if (!token->childBreakTokens().empty()) {
      std::unordered_map<const LayoutBox*, GridItem*> byBox;
      for (GridItem& item : items_) byBox.emplace(item.box, &item);
      for (const RefPtr<const RefCountedBase>& child : token->childBreakTokens()) {
        const auto* itemToken = dynamic_cast<const BlockBreakToken*>(child.get());
        const auto it = itemToken ? byBox.find(&itemToken->box()) : byBox.end();
        if (it != byBox.end()) plan.resumed.emplace_back(it->second, RefPtr<const BlockBreakToken>(itemToken));
      }
    }
  }
  // The items by the row they start in and by the line they end at, so that each row looks at its own only.
  std::vector<GridItem*> byStart, byEnd;
  for (GridItem& item : items_) {
    byEnd.push_back(&item);
    if (item.area.rows.start >= plan.firstRow) byStart.push_back(&item);
  }
  std::stable_sort(byStart.begin(), byStart.end(), [](const GridItem* x, const GridItem* y) { return x->area.rows.start < y->area.rows.start; });
  std::stable_sort(byEnd.begin(), byEnd.end(), [](const GridItem* x, const GridItem* y) { return x->area.rows.end < y->area.rows.end; });
  const auto range = [](std::vector<GridItem*>& list, int value, bool byStartRow) {
    const auto key = [byStartRow](const GridItem* item) { return byStartRow ? item->area.rows.start : item->area.rows.end; };
    const auto lo = std::partition_point(list.begin(), list.end(), [&](const GridItem* item) { return key(item) < value; });
    const auto hi = std::partition_point(lo, list.end(), [&](const GridItem* item) { return key(item) <= value; });
    return std::make_pair(lo, hi);
  };
  LayoutUnit spaceLeft = fragmentainerSpaceLeft(*m_.space, LayoutUnit());
  // Every fragment after the first takes something, so that the grid comes to an end.
  if (plan.index > 0) spaceLeft = gfx::layoutMax(spaceLeft, LayoutUnit(1));
  plan.end = plan.flowStart + spaceLeft;
  plan.endRow = count;
  plan.nextAdjust = plan.adjust;
  const LayoutUnit adjust = plan.adjust;
  const FragmentationType type = m_.space->fragmentationType();
  for (int i = plan.firstRow; i < count; ++i) {
    const LayoutUnit start = rows.offsets[i] + adjust;
    const auto breakBefore = [&](LayoutUnit nextAdjust, bool forced) {
      plan.endRow = i;
      plan.nextAdjust = nextAdjust;
      plan.forcedBreak = forced;
    };
    if (start >= plan.end) {
      // The row starts in a later fragmentainer. Box Alignment 3 §8.1: a gap next to the break is cut off, the row after it
      // is at the top of the next one; otherwise what is before it goes on there (a row or padding that broke).
      const LayoutUnit previousEnd = i > 0 ? rows.offsets[i - 1] + rows.sizes[i - 1] + adjust : start;
      breakBefore(previousEnd <= plan.end ? plan.end - rows.offsets[i] : adjust, false);
      break;
    }
    const auto [startsBegin, startsEnd] = range(byStart, i, true);
    if (i > plan.firstRow) {
      // §13, CSS Fragmentation 3 §3.1: a forced break before an item or after one is a break between its rows.
      const auto [endsBegin, endsEnd] = range(byEnd, i, false);
      const bool forced = std::any_of(startsBegin, startsEnd, [&](const GridItem* item) { return isForcedBreak(item->style->breakBefore(), type); }) ||
                          std::any_of(endsBegin, endsEnd, [&](const GridItem* item) { return isForcedBreak(item->style->breakAfter(), type); });
      if (forced) {
        breakBefore(plan.end - rows.offsets[i], true);
        break;
      }
      const bool push = std::any_of(startsBegin, startsEnd, [&](GridItem* item) {
        return (isMonolithic(*item) || avoidsBreakInside(item->style->breakInside(), type)) && monolithicEnd(*item, start) > plan.end;
      });
      if (push) {
        breakBefore(plan.end - rows.offsets[i], false);
        break;
      }
    }
    // The row is in this fragment. What cannot break and was not pushed has nowhere better to go: from the row it ends in, the
    // fragment grows to hold it (as Chrome's does; an item spanning into a row that a break pushes on does not count).
    const auto [endingBegin, endingEnd] = range(byEnd, i + 1, false);
    for (auto it = endingBegin; it != endingEnd; ++it) {
      GridItem& item = **it;
      if (item.area.rows.start < plan.firstRow || !isMonolithic(item)) continue;
      plan.end = gfx::layoutMax(plan.end, monolithicEnd(item, rows.offsets[item.area.rows.start] + adjust));
    }
  }
  plan_ = std::move(plan);
}

std::optional<LayoutUnit> GridNode::itemFragmentainerOffset(const GridItem& item, LayoutUnit localBlockOffset) const {
  if (!plan_ || isMonolithic(item)) return std::nullopt;
  return m_.space->fragmentainerOffset() + localBlockOffset;
}

// §10.1 in a fragmented grid: a box in a grid area goes with the row its area starts in; one at the padding edge, or that takes
// its static position, with the first fragment.
bool GridNode::outOfFlowInThisFragment(const LayoutBox& child) const {
  if (!plan_) return true;
  const GridAxisState& rows = axis(GridAxis::Rows);
  if (child.containingBlock() == box() && !child.style().gridRowStart().isAuto()) {
    const GridResolvedLines lines = resolveGridLines(child.style(), GridAxis::Rows, rows.definition);
    const int line = lines.start + rows.startOffset;
    if (lines.definite && line >= 0 && line <= rows.trackCount && rows.trackCount > 0)
      return plan_->holdsRow(std::min(line, rows.trackCount - 1));
  }
  return plan_->index == 0;
}

void GridNode::finishFragment(BoxFragmentBuilder& builder, LayoutUnit intrinsicBlockSize) {
  GridFragmentPlan& plan = *plan_;
  // The block size of the grid, with what the breaks so far have moved its rows by (Blink adds its row offset adjustments to the
  // intrinsic block size).
  const LayoutUnit total = computeBlockSize(intrinsicBlockSize + plan.nextAdjust);
  const LayoutUnit spaceLeft = plan.end - plan.flowStart;
  const LayoutUnit remaining = total - plan.consumed;
  const bool contentGoesOn = plan.endRow < axis(GridAxis::Rows).trackCount || !plan.itemTokens.empty();
  LayoutUnit size;
  bool breaks = true;
  if (contentGoesOn) {
    // A fragment that breaks inside takes the rest of the fragmentainer, as far as the box reaches.
    size = gfx::layoutMin(remaining.clampNegativeToZero(), spaceLeft);
  } else if (remaining <= spaceLeft) {
    size = remaining.clampNegativeToZero();
    breaks = false;
  } else {
    // Only the box goes on: a block size larger than its content, or the block-end border and padding, which do not break.
    const LayoutUnit contentLeft = total - m_.bsp.blockEnd - plan.consumed;
    if (contentLeft > spaceLeft) {
      size = spaceLeft;
    } else if (contentLeft > LayoutUnit()) {
      size = contentLeft;
    } else {
      size = remaining;  // border and padding larger than a fragmentainer: here, overflowing it
      breaks = false;
    }
  }
  builder.setFragmentBlockSize(size);
  builder.setIntrinsicBlockSize(size);
  // CSS Fragmentation 3 §5.4 box-decoration-break: slice. The block-start edge is in the first fragment, the block-end one in
  // the last.
  BoxStrut borders = m_.borders, padding = m_.padding;
  if (plan.index > 0) borders.blockStart = padding.blockStart = LayoutUnit();
  if (breaks) borders.blockEnd = padding.blockEnd = LayoutUnit();
  builder.setBorders(borders);
  builder.setPadding(padding);
  builder.setFragmentIndex(plan.index);
  builder.setIsFirstForNode(plan.index == 0);
  builder.setIsLastForNode(!breaks);
  builder.setConsumedBlockSize(plan.consumed);
  if (!breaks) return;
  if (avoidsBreakInside(style().breakInside(), m_.space->fragmentationType())) builder.setBreakAppeal(BreakAppeal::ViolatingBreakAvoid);
  BlockBreakToken::Init init;
  init.box = box();
  init.consumedBlockSize = plan.consumed + size;
  init.sequenceNumber = plan.index + 1;
  init.childBreakTokens = plan.itemTokens;
  init.isForcedBreak = plan.forcedBreak;
  init.isAtBlockEnd = !contentGoesOn;
  RefPtr<const BlockBreakToken> token = BlockBreakToken::create(std::move(init));
  std::vector<GridBoxData::Resume>& resumes = boxData_->resumes;
  if (resumes.size() >= kMaxResumes) resumes.erase(resumes.begin());
  // Content that goes on does so at the top of the next fragmentainer, wherever the box itself ended.
  const LayoutUnit nextFlowStart = contentGoesOn ? plan.end : plan.flowStart + size;
  resumes.push_back({token, plan.endRow, plan.nextAdjust, nextFlowStart, geometryGeneration_});
  builder.setBreakToken(std::move(token));
}

}  // namespace web::layout
