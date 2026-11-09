// CSS Grid Layout 2 (docs/design/layout.md §11): §6 grid items, §7-§8 the grid and placing items in it, §9 subgrids, §10
// abspos, §11 alignment, §12 the layout algorithm, after Blink's GridLayoutAlgorithm. Track sizing itself is in
// grid_track_sizing.cpp, items and their contributions in grid_items.cpp, placement in grid_placement.cpp.
//
// Deliberate deviations from the plain spec, all Chrome's:
//   * Under min- and max-content constraints items contribute as ever, not with the spec's limited contributions (§12.5 only
//     has the free space differ), and the automatic minimum of a track never takes a max-content contribution.
//   * A subgrid with an indefinite span spans 1 track, whatever its <line-name-list> holds (§9.2 says the list decides).
//   * justify-self: baseline on an item with no baseline in that axis synthesizes one from the box, at its start in an LTR grid.
//   * A grid's tracks count for the scrollable overflow of the grid itself when it is a scroll container, and not beyond it.
//   * §12.1 steps 3 and 4 are run after the block size of the grid is decided, which they do not change; and only for items that
//     said their size goes by the block size or are orthogonal, not for those in subgrids.
//   * Rows are sized again with the final block size of the grid only for percentages and flexible tracks (§12.1 step 5 has that
//     for alignment only; §12.6's "redo" for max-height is not there either).
//   * In a subgridded axis, lines past the end hold while auto-placing, and lines before the start leave room for auto-placed
//     items that all end up in the last track; the margin, border and padding of a subgrid raise the base size of its edge tracks
//     through one hypothetical item each, of just that size (§9 has them take spans and sizes from the items next to them).
//   * The static position of an out-of-flow child is in the padding box when the grid is its containing block (§10.2: content box).
//
// Fragmentation (§13) is in grid_fragmentation.cpp.
//
// Owned by layout-grid (replaces the wave-0 block flow fallback).
#include <algorithm>

#include "layout/container/container_hook.h"
#include "layout/fragmentation/fragmentation_utils.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/grid/grid_node.h"
#include "layout/layout_algorithm.h"
#include "layout/length_utils.h"
#include "style/types/box.h"

namespace web::layout {

namespace {

// §7.2.3.2: what comes before the auto-repeat in a track list, and how many tracks a repetition has.
int countTracks(const std::vector<style::GridTrackEntry>& entries, int depth = 0) {
  int n = 0;
  for (const style::GridTrackEntry& e : entries) {
    if (e.kind == style::GridTrackEntry::Kind::Track) ++n;
    else if (e.kind == style::GridTrackEntry::Kind::Repeat && e.repeat && depth < 8)
      n += countTracks(e.repeat->entries, depth + 1) * (e.repeat->isAuto() ? 1 : std::max(1, e.repeat->count));
    if (n > style::kGridMaxTracks) return style::kGridMaxTracks;
  }
  return n;
}

const style::GridRepeat* autoRepeatOf(const style::GridTrackList& list, int* before) {
  int count = 0;
  for (const style::GridTrackEntry& e : list.entries) {
    if (e.kind == style::GridTrackEntry::Kind::Track) {
      ++count;
    } else if (e.kind == style::GridTrackEntry::Kind::Repeat && e.repeat) {
      if (e.repeat->isAuto()) {
        if (before) *before = count;
        return e.repeat.get();
      }
      count += countTracks(e.repeat->entries) * std::max(1, e.repeat->count);
    }
  }
  return nullptr;
}

bool hasGridPlacement(const style::ComputedStyle& s) {
  return !s.gridColumnStart().isAuto() || !s.gridColumnEnd().isAuto() || !s.gridRowStart().isAuto() || !s.gridRowEnd().isAuto();
}

const style::GridPosition& placementOf(const style::ComputedStyle& s, GridAxis a, bool start) {
  if (a == GridAxis::Columns) return start ? s.gridColumnStart() : s.gridColumnEnd();
  return start ? s.gridRowStart() : s.gridRowEnd();
}

LayoutUnit positiveOrZero(LayoutUnit v) { return v.clampNegativeToZero(); }

// §12.1 steps 3 and 4 lay items out once more. Nested grids that all depend on their rows would multiply that level by level, so
// from a few levels down it stops: what is that deep gets the sizes of the first pass. Main thread only, as all of layout.
constexpr int kMaxNestedAdditionalPasses = 3;
int gAdditionalPassDepth = 0;

bool enterAdditionalPass() {
  if (gAdditionalPassDepth >= kMaxNestedAdditionalPasses) return false;
  ++gAdditionalPassDepth;
  return true;
}

void leaveAdditionalPass() { --gAdditionalPassDepth; }

LayoutUnit logicalAlong(LogicalSize s, GridAxis a) { return a == GridAxis::Columns ? s.inlineSize : s.blockSize; }

// §11.3: an item's offset in its area.
LayoutUnit alignmentOffset(LayoutUnit areaSize, LayoutUnit size, LayoutUnit marginStart, LayoutUnit marginEnd, GridAxisEdge edge, bool safe,
                           LayoutUnit baselineOffset) {
  const LayoutUnit freeSpace = areaSize - size - marginStart - marginEnd;
  // Safe: overflow only at the end, where it can be reached.
  if (safe && freeSpace < LayoutUnit()) return marginStart;
  switch (edge) {
    case GridAxisEdge::Start: return marginStart;
    case GridAxisEdge::Center: return marginStart + freeSpace / 2;
    case GridAxisEdge::End: return marginStart + freeSpace;
    case GridAxisEdge::Baseline: return baselineOffset;
  }
  return marginStart;
}

bool hasPercentOrStretch(const style::Length& l) { return l.hasPercent() || l.type() == style::Length::Type::Stretch; }

// CSS 2.1 §10.3.7-style insets of an out-of-flow box in the logical axes of the grid.
struct LogicalInsets {
  std::optional<LayoutUnit> start, end;
};

LogicalInsets insetsAlong(const style::ComputedStyle& s, GridAxisDirection d, LayoutUnit base) {
  const style::Length& first = d.horizontal ? s.left() : s.top();
  const style::Length& second = d.horizontal ? s.right() : s.bottom();
  const auto resolve = [&](const style::Length& l) -> std::optional<LayoutUnit> {
    if (!l.isSpecified()) return std::nullopt;
    return l.resolve(base);
  };
  LogicalInsets insets;
  insets.start = resolve(d.reversed ? second : first);
  insets.end = resolve(d.reversed ? first : second);
  return insets;
}

}  // namespace

GridBoxData* gridBoxData(LayoutBox& box) {
  auto* data = dynamic_cast<GridBoxData*>(box.algorithmData());
  if (data) return data;
  auto created = std::make_unique<GridBoxData>();
  data = created.get();
  box.setAlgorithmData(std::move(created));
  return data;
}

GridNode::GridNode(const BlockNode& node, GridNode* parent, GridItem* parentItem)
    : node_(node), parent_(parent), parentItem_(parentItem), wd_(node.style().writingDirection()) {
  boxData_ = gridBoxData(*node_.box());
  if (parent_) boxData_->subgridNode = this;
}

GridNode::~GridNode() {
  if (parent_) boxData_->subgridNode = nullptr;
}

// --- Spaces ----------------------------------------------------------------------------------------------------------------

void GridNode::setSpace(const ConstraintSpace& space, SpaceMode mode) {
  m_.space = &space;
  wd_ = space.writingDirection();
  m_.borders = computeBorders(space, node_);
  m_.padding = computePadding(space, style());
  m_.scrollbars = computeScrollbars(space, node_);
  m_.bp = m_.borders + m_.padding;
  m_.bsp = m_.bp + m_.scrollbars;
  const style::ComputedStyle& s = style();
  const LogicalSize spaceAvailable = space.availableSize();
  if (mode == SpaceMode::Layout) {
    m_.inlineSize = computeInlineSizeForFragment(space, node_, m_.bp);
  } else if (mode == SpaceMode::Provisional && spaceAvailable.inlineSize != kIndefiniteSize) {
    // While a parent works its subgrid's contents may not be there yet: nothing to ask for intrinsic sizes.
    const MinMaxSizes noContents{m_.bp.inlineSum(), m_.bp.inlineSum()};
    m_.inlineSize = computeInlineSizeForFragment(space, node_, m_.bp, built_ ? nullptr : &noContents);
  } else {
    m_.inlineSize = kIndefiniteSize;
  }
  m_.available.inlineSize = m_.inlineSize == kIndefiniteSize ? kIndefiniteSize : positiveOrZero(m_.inlineSize - m_.bsp.inlineSum());
  m_.minAvailable.inlineSize = m_.maxAvailable.inlineSize = m_.available.inlineSize;
  if (m_.available.inlineSize == kIndefiniteSize) {
    // §7.2.3.2 and §12.7: the limits on the size being found. A keyword among them would be cyclic: it counts as none.
    const auto definite = [&](const style::Length& l) {
      return l.isSpecified() && !(l.hasPercent() && space.percentageResolutionSize().inlineSize == kIndefiniteSize);
    };
    const style::Length& minLength = logicalWidthLength(s, LengthKind::Min);
    const style::Length& maxLength = logicalWidthLength(s, LengthKind::Max);
    const auto noIntrinsic = std::function<MinMaxSizesResult()>();
    m_.minAvailable.inlineSize = definite(minLength)
        ? positiveOrZero(resolveInlineLength(space, s, m_.bp, noIntrinsic, minLength, LengthKind::Min) - m_.bsp.inlineSum()) : LayoutUnit();
    m_.maxAvailable.inlineSize = definite(maxLength)
        ? positiveOrZero(resolveInlineLength(space, s, m_.bp, noIntrinsic, maxLength, LengthKind::Max) - m_.bsp.inlineSum()) : LayoutUnit::max();
    m_.maxAvailable.inlineSize = gfx::layoutMax(m_.maxAvailable.inlineSize, m_.minAvailable.inlineSize);
  }
  const LayoutUnit initialBlock = space.isInitialBlockSizeIndefinite() ? kIndefiniteSize : computeBlockSize(kIndefiniteSize);
  m_.available.blockSize = initialBlock == kIndefiniteSize ? kIndefiniteSize : positiveOrZero(initialBlock - m_.bsp.blockSum());
  m_.minAvailable.blockSize = m_.maxAvailable.blockSize = m_.available.blockSize;
  if (m_.available.blockSize == kIndefiniteSize) {
    const MinMaxSizes sizes = computeMinMaxBlockSizes(space, node_, m_.bp, kIndefiniteSize);
    m_.minAvailable.blockSize = positiveOrZero(sizes.minSize - m_.bsp.blockSum());
    m_.maxAvailable.blockSize = sizes.maxSize == LayoutUnit::max() ? sizes.maxSize : positiveOrZero(sizes.maxSize - m_.bsp.blockSum());
  }
}

LayoutUnit GridNode::computeBlockSize(LayoutUnit intrinsicBlockSize) const {
  const ConstraintSpace& space = *m_.space;
  // HTML quirks "the html element fills the viewport" and "the body element fills the html element".
  if (isQuirkyAndFillsViewport(*box()) && logicalHeightLength(style(), LengthKind::Main).isAuto() && space.availableSize().blockSize != kIndefiniteSize) {
    const LayoutUnit margins = computePhysicalMargins(style(), space.marginPaddingPercentageBase()).toLogical(wd_).blockSum();
    const MinMaxSizes limits = computeMinMaxBlockSizes(space, node_, m_.bp, intrinsicBlockSize);
    const LayoutUnit fill = gfx::layoutMax(gfx::layoutMax(space.availableSize().blockSize - margins, m_.bp.blockSum()), intrinsicBlockSize);
    return gfx::layoutMax(limits.minSize, gfx::layoutMin(fill, limits.maxSize));
  }
  return computeBlockSizeForFragment(space, node_, m_.bp, intrinsicBlockSize,
                                     m_.inlineSize == kIndefiniteSize ? std::nullopt : std::optional<LayoutUnit>(m_.inlineSize));
}

// --- §7-§8: the grid and what is in it -------------------------------------------------------------------------------------

void GridNode::collectChildren() {
  // CSS Contain 2 §4.1.1: content-visibility: hidden skips the contents; the tracks stay.
  if (style().contentVisibility() == style::EContentVisibility::Hidden) return;
  for (LayoutObject* c = box()->firstChild(); c; c = c->nextSibling()) {
    if (!c->isBox() || c->isListMarker()) continue;
    auto* child = static_cast<LayoutBox*>(c);
    if (c->isOutOfFlowPositioned()) {
      outOfFlow_.push_back(child);
      continue;
    }
    GridItem item;
    item.box = child;
    item.style = &child->style();
    items_.push_back(item);
  }
  // §8.2 order-modified document order (CSS Display 3 §3.1).
  std::stable_sort(items_.begin(), items_.end(), [](const GridItem& a, const GridItem& b) { return a.style->order() < b.style->order(); });
}

// §7.2.3.2: how many times an auto-repeat runs.
int GridNode::computeAutoRepetitions(GridAxis a, const style::GridTrackList& list) const {
  int before = 0;
  const style::GridRepeat* repeat = autoRepeatOf(list, &before);
  if (!repeat) return 0;
  if (list.subgrid) {
    // §9.2: as often as lines of the subgrid are left for it, names beyond those being ignored.
    if (!parent_) return 0;
    const int lines = parentItem_->span(parentAxisFor(a)).size() + 1;
    int fixedLines = 0, perRepetition = 0;
    for (const style::GridTrackEntry& e : list.entries) {
      if (e.kind == style::GridTrackEntry::Kind::Names) ++fixedLines;
      else if (e.kind == style::GridTrackEntry::Kind::Repeat && e.repeat) {
        const int names = static_cast<int>(std::count_if(e.repeat->entries.begin(), e.repeat->entries.end(),
                                                         [](const style::GridTrackEntry& n) { return n.kind == style::GridTrackEntry::Kind::Names; }));
        if (e.repeat->isAuto()) perRepetition = names;
        else fixedLines += names * std::max(1, e.repeat->count);
      }
    }
    return perRepetition > 0 ? std::max(0, (lines - fixedLines) / perRepetition) : 0;
  }
  LayoutUnit minSize = available(a), maxSize = available(a);
  if (minSize == kIndefiniteSize) {
    minSize = minAvailable(a);
    maxSize = maxAvailable(a);
  }
  const LayoutUnit percentBase = minSize == kIndefiniteSize ? LayoutUnit() : minSize;
  const LayoutUnit gutter = computeGutter(a);
  // Each track as its max sizing function if that is definite, else its min one; §7.2.3.2 floors them at 1px in the repeat so
  // that the count is finite.
  const auto trackSize = [&](const style::GridTrackSize& t) {
    const bool fixedMin = t.hasFixedMin() && !(t.min.length.hasPercent() && minSize == kIndefiniteSize);
    const bool fixedMax = t.hasFixedMax() && !(t.max.length.hasPercent() && minSize == kIndefiniteSize);
    const LayoutUnit lo = fixedMin ? t.min.length.resolve(percentBase) : LayoutUnit();
    const LayoutUnit hi = fixedMax ? t.max.length.resolve(percentBase) : LayoutUnit();
    return fixedMin && fixedMax ? gfx::layoutMax(lo, hi) : fixedMax ? hi : lo;
  };
  style::GridTrackList repeatList;
  repeatList.entries = repeat->entries;
  style::GridTrackSizes repeatTracks;
  repeatList.expand(0, &repeatTracks, nullptr);
  LayoutUnit repeatSize;
  for (const style::GridTrackSize& t : repeatTracks) repeatSize += gfx::layoutMax(trackSize(t), LayoutUnit(1)) + gutter;
  if (repeatSize <= LayoutUnit()) return 1;
  style::GridTrackSizes allOnce;
  list.expand(1, &allOnce, nullptr);
  LayoutUnit otherSize;
  for (size_t i = 0; i < allOnce.size(); ++i) {
    const int index = static_cast<int>(i);
    if (index >= before && index < before + static_cast<int>(repeatTracks.size())) continue;
    otherSize += trackSize(allOnce[i]) + gutter;
  }
  otherSize -= gutter;  // what has no track after it
  int repetitions = 1;
  if (maxSize != kIndefiniteSize && maxSize != LayoutUnit::max()) {
    const double count = std::floor((maxSize - otherSize).toDouble() / repeatSize.toDouble());
    repetitions = std::max(1, count > style::kGridMaxTracks ? style::kGridMaxTracks : static_cast<int>(count));
  }
  if (available(a) == kIndefiniteSize && minSize != kIndefiniteSize && minSize > LayoutUnit()) {
    const double count = std::ceil((minSize - otherSize).toDouble() / repeatSize.toDouble());
    repetitions = std::max(repetitions, count > style::kGridMaxTracks ? style::kGridMaxTracks : static_cast<int>(count));
  }
  const int otherTracks = static_cast<int>(allOnce.size()) - static_cast<int>(repeatTracks.size());
  const int perRepetition = std::max(static_cast<int>(repeatTracks.size()), 1);
  return std::min(repetitions, std::max((style::kGridMaxTracks - otherTracks) / perRepetition, 1));
}

// §7.1 the explicit grid: the track list and grid-template-areas.
void GridNode::initExplicitGrid(GridAxis a) {
  const style::ComputedStyle& s = style();
  GridAxisState& st = axis(a);
  GridAxisDefinition& d = st.definition;
  const style::GridTrackList& list = a == GridAxis::Columns ? s.gridTemplateColumns() : s.gridTemplateRows();
  d.autoTracks = a == GridAxis::Columns ? &s.gridAutoColumns() : &s.gridAutoRows();
  std::vector<std::vector<AtomicString>> lineNames;
  // §9: `subgrid` where there is no parent grid to share with computes as `none`.
  const bool subgridded = list.subgrid && parent_ != nullptr;
  boxData_->autoRepetitions[axisIndex(a)] = 0;
  if (!list.subgrid || subgridded) {
    const int repetitions = computeAutoRepetitions(a, list);
    boxData_->autoRepetitions[axisIndex(a)] = repetitions;
    list.expand(static_cast<size_t>(repetitions), subgridded ? nullptr : &d.templateTracks, &lineNames);
    if (!subgridded) {
      int before = 0;
      if (const style::GridRepeat* repeat = autoRepeatOf(list, &before)) {
        d.autoRepeatStart = before;
        d.autoRepeatCount = countTracks(repeat->entries) * repetitions;
        d.autoFit = repeat->mode == style::GridRepeat::Mode::AutoFit;
      }
    }
  }
  d.subgridded = subgridded;
  d.explicitTracks = subgridded ? parentItem_->span(parentAxisFor(a)).size() : static_cast<int>(d.templateTracks.size());
  const int lineLimit = subgridded ? d.explicitTracks + 1 : static_cast<int>(lineNames.size());
  for (int line = 0; line < static_cast<int>(lineNames.size()) && line < lineLimit; ++line) {
    for (const AtomicString& name : lineNames[line]) d.names.add(name, line);
  }
  // §7.3.2: every area names the lines on its edges.
  const style::GridTemplateAreas& areas = s.gridTemplateAreas();
  if (!areas.isNone()) {
    if (!subgridded) d.explicitTracks = std::max(d.explicitTracks, static_cast<int>(a == GridAxis::Columns ? areas.columnCount() : areas.rowCount()));
    for (const css::CSSGridTemplateAreasValue::Area& area : *areas.areas()) {
      const int start = static_cast<int>(a == GridAxis::Columns ? area.columnStart : area.rowStart) - 1;
      const int end = static_cast<int>(a == GridAxis::Columns ? area.columnEnd : area.rowEnd) - 1;
      d.names.add(AtomicString(area.name.string() + "-start"), start);
      d.names.add(AtomicString(area.name.string() + "-end"), end);
    }
  }
  // §9.2: the lines of a subgrid also have the names of the parent's lines they coincide with.
  if (subgridded) {
    const GridAxis parentAxis = parentAxisFor(a);
    const GridAxisState& from = parent_->axis(parentAxis);
    const GridSpan span = parentItem_->span(parentAxis);
    const int first = span.start - from.startOffset, last = span.end - from.startOffset;
    const bool reversed = isReversedAgainstParent(a);
    from.definition.names.forEach([&](const AtomicString& name, const std::vector<int>& lines) {
      for (auto it = std::lower_bound(lines.begin(), lines.end(), first); it != lines.end() && *it <= last; ++it)
        d.names.add(name, reversed ? last - *it : *it - first);
    });
  }
  d.names.finish();
}

void GridNode::runPlacement() {
  std::vector<const style::ComputedStyle*> styles;
  styles.reserve(items_.size());
  for (const GridItem& item : items_) styles.push_back(item.style);
  GridPlacementResult placed = placeGridItems(styles, style().gridAutoFlow(), axis(GridAxis::Columns).definition, axis(GridAxis::Rows).definition);
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
    GridAxisState& st = axis(a);
    st.startOffset = placed.startOffset[axisIndex(a)];
    boxData_->startOffset[axisIndex(a)] = st.startOffset;
    st.trackCount = placed.trackCount[axisIndex(a)];
    if (st.definition.autoFit) st.occupied.assign(st.trackCount, 0);
  }
  for (size_t i = 0; i < items_.size(); ++i) {
    items_[i].area = placed.areas[i];
    for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
      GridAxisState& st = axis(a);
      if (st.definition.autoFit) {
        const GridSpan& span = items_[i].span(a);
        std::fill(st.occupied.begin() + span.start, st.occupied.begin() + span.end, 1);
      }
    }
  }
}

void GridNode::buildSubgrids() {
  bool any = false;
  for (const GridItem& item : items_) any = any || item.subgridded[0] || item.subgridded[1];
  if (!any) return;
  // A subgrid's own auto-repeats go by the size of its area, as far as that is known up front.
  initAxis(GridAxis::Columns);
  initAxis(GridAxis::Rows);
  for (GridItem& item : items_) {
    if (!item.subgridded[0] && !item.subgridded[1]) continue;
    auto subgrid = std::make_unique<GridNode>(BlockNode(item.box), this, &item);
    item.subgrid = subgrid.get();
    prepareSubgrid(item);
    subgrid->build();
    subgrids_.push_back(std::move(subgrid));
  }
}

void GridNode::build() {
  collectChildren();
  initExplicitGrid(GridAxis::Columns);
  initExplicitGrid(GridAxis::Rows);
  runPlacement();
  for (GridItem& item : items_) initItem(item);
  buildSubgrids();
  built_ = true;
}

// --- §12.1 the grid sizing algorithm ---------------------------------------------------------------------------------------

LayoutUnit GridNode::computeGutter(GridAxis a) const {
  const style::Length& gap = a == GridAxis::Columns ? style().columnGap() : style().rowGap();
  if (!gap.isSpecified()) {
    // §9: `normal` in a subgridded axis is the parent's gap, with what content alignment adds to it; else 0.
    if (parent_ && axis(a).isSubgridded()) return parent_->axis(parentAxisFor(a)).fullGutter;
    return LayoutUnit();
  }
  return positiveOrZero(gap.resolve(available(a).clampIndefiniteToZero()));
}

void GridNode::prepareSubgrid(GridItem& item) {
  GridNode& subgrid = *item.subgrid;
  subgrid.spaceStorage_ = layoutSpace(item, areaSize(item));
  subgrid.setSpace(subgrid.spaceStorage_, SpaceMode::Provisional);
}

void GridNode::initAxis(GridAxis a) {
  GridAxisState& st = axis(a);
  st.gutter = computeGutter(a);
  if (st.isSubgridded()) {
    deriveGeometryFromParent(a);
  } else {
    initTracks(a);
    cacheInitialGeometry(a);
  }
  for (GridItem& item : items_) {
    if (!item.subgrid) continue;
    prepareSubgrid(item);
    item.subgrid->initAxis(item.subgrid->axisForParentAxis(a));
  }
}

void GridNode::completeAxis(GridAxis a, GridSizingConstraint constraint, bool* needsAdditionalPass) {
  GridAxisState& st = axis(a);
  if (st.isSubgridded()) {
    deriveGeometryFromParent(a);
  } else {
    sizeTracks(a, constraint, needsAdditionalPass);
    cacheFinalGeometry(a, constraint);
  }
  if (subgrids_.empty()) return;
  for (GridItem& item : items_) {
    if (!item.subgrid) continue;
    prepareSubgrid(item);
    GridNode& subgrid = *item.subgrid;
    const GridAxis own = subgrid.axisForParentAxis(a);
    if (subgrid.axis(own).isSubgridded()) {
      subgrid.axis(own).gutter = subgrid.computeGutter(own);
      subgrid.completeAxis(own, GridSizingConstraint::Layout, needsAdditionalPass);
    } else if (a == GridAxis::Columns) {
      // §12.1: a subgrid's own columns are sized in its area before what is in it takes part in sizing the shared rows.
      subgrid.initAxis(own);
      subgrid.completeAxis(own, GridSizingConstraint::Layout, needsAdditionalPass);
    }
  }
}

void GridNode::computeGeometry(LayoutUnit* intrinsicBlockSize) {
  const LayoutUnit initialBlockAvailable = m_.available.blockSize;
  std::optional<LayoutUnit> containedBlockSize;
  // CSS Contain 2 §3.1: with size containment the tracks are sized as if there were no items to find the block size.
  if (initialBlockAvailable == kIndefiniteSize && shouldApplyBlockSizeContainment(*box())) {
    const LayoutUnit overriding = overrideIntrinsicContentBlockSize(*box());
    if (overriding != kIndefiniteSize) {
      containedBlockSize = overriding;
    } else {
      std::vector<GridItem> saved;
      saved.swap(items_);
      std::vector<std::unique_ptr<GridNode>> savedSubgrids;
      savedSubgrids.swap(subgrids_);
      initAxis(GridAxis::Rows);
      completeAxis(GridAxis::Rows, GridSizingConstraint::Layout, nullptr);
      containedBlockSize = totalTrackSize(axis(GridAxis::Rows));
      items_.swap(saved);
      subgrids_.swap(savedSubgrids);
    }
    *containedBlockSize += m_.bsp.blockSum();
    const LayoutUnit blockSize = computeBlockSize(*containedBlockSize);
    m_.available.blockSize = m_.minAvailable.blockSize = m_.maxAvailable.blockSize = positiveOrZero(blockSize - m_.bsp.blockSum());
  }
  bool needsAdditionalPass = false;
  initAxis(GridAxis::Columns);
  initAxis(GridAxis::Rows);
  completeAxis(GridAxis::Columns, GridSizingConstraint::Layout, &needsAdditionalPass);
  completeAxis(GridAxis::Rows, GridSizingConstraint::Layout, nullptr);
  const GridAxisState& rows = axis(GridAxis::Rows);
  const LayoutUnit rowsSize = rows.isSubgridded()
      ? (rows.trackCount ? spanSize(GridAxis::Rows, {0, rows.trackCount}).clampIndefiniteToZero() : LayoutUnit())
      : totalTrackSize(rows);
  *intrinsicBlockSize = containedBlockSize ? *containedBlockSize : rowsSize + m_.bsp.blockSum();
  // §12.1 steps 3 and 4: once more with the rows known, for what depends on them. As in Chrome the size of the grid stays as found
  // in the first pass, and the tracks may overflow it.
  if (needsAdditionalPass && enterAdditionalPass()) {
    initAxis(GridAxis::Columns);
    completeAxis(GridAxis::Columns, GridSizingConstraint::Layout, nullptr);
    initAxis(GridAxis::Rows);
    completeAxis(GridAxis::Rows, GridSizingConstraint::Layout, nullptr);
    leaveAdditionalPass();
  }
  blockSize_ = computeBlockSize(*intrinsicBlockSize);
  // §12.1 step 5: the size of the grid container is known now. Percentages of it and flexible tracks go by it (that is what
  // Chrome sizes the rows again for, nothing else), and the alignment of the rows.
  if (m_.available.blockSize == kIndefiniteSize) {
    const LayoutUnit known = positiveOrZero(blockSize_ - m_.bsp.blockSum());
    m_.available.blockSize = m_.minAvailable.blockSize = m_.maxAvailable.blockSize = known;
    if (!rows.isSubgridded()) {
      bool dependsOnSize = style().rowGap().hasPercent();
      for (int i = 0; i < rows.trackCount && !dependsOnSize; ++i) {
        const style::GridTrackSize& def = rows.definition.trackDefinition(i - rows.startOffset);
        dependsOnSize = (def.hasFixedMin() && def.min.length.hasPercent()) || (def.hasFixedMax() && def.max.length.hasPercent()) ||
                        (def.isFitContent() && def.fitContentLimit.hasPercent()) || def.max.isFlex();
      }
      if (dependsOnSize) {
        initAxis(GridAxis::Rows);
        completeAxis(GridAxis::Rows, GridSizingConstraint::Layout, nullptr);
      } else {
        cacheFinalGeometry(GridAxis::Rows, GridSizingConstraint::Layout);
      }
    } else {
      completeAxis(GridAxis::Rows, GridSizingConstraint::Layout, nullptr);
    }
  }
}

// CSS Sizing 3 §4-§5: the min- and max-content sizes of the grid are the sum of its columns under those constraints (§12.2).
MinMaxSizesResult GridNode::computeIntrinsicSizes() {
  const GridAxisState& columns = axis(GridAxis::Columns);
  dependsOnBlockConstraints_ = false;
  if (columns.isSubgridded()) {
    initAxis(GridAxis::Columns);
    const LayoutUnit size = columns.trackCount ? spanSize(GridAxis::Columns, {0, columns.trackCount}).clampIndefiniteToZero() : LayoutUnit();
    return {{size + m_.bsp.inlineSum(), size + m_.bsp.inlineSum()}, true};  // not for the box to keep: the tracks are the parent's
  }
  // CSS Contain 2 §3.2 inline-size containment: sized as if it had no items, so its explicit tracks stay; CSS Sizing 4 §5.2
  // contain-intrinsic-inline-size takes the place of all of that.
  const bool contained = shouldApplyInlineSizeContainment(*box());
  std::vector<GridItem> savedItems;
  std::vector<std::unique_ptr<GridNode>> savedSubgrids;
  if (contained) {
    const LayoutUnit overriding = overrideIntrinsicContentInlineSize(*box());
    if (overriding != kIndefiniteSize) return {{overriding + m_.bsp.inlineSum(), overriding + m_.bsp.inlineSum()}, false};
    savedItems.swap(items_);
    savedSubgrids.swap(subgrids_);
  }
  initAxis(GridAxis::Rows);
  const auto columnsTotal = [&](GridSizingConstraint constraint) {
    bool needsAdditionalPass = false;
    initAxis(GridAxis::Columns);
    completeAxis(GridAxis::Columns, constraint, &needsAdditionalPass);
    if (needsAdditionalPass && enterAdditionalPass()) {
      initAxis(GridAxis::Rows);
      completeAxis(GridAxis::Rows, constraint, nullptr);
      initAxis(GridAxis::Columns);
      completeAxis(GridAxis::Columns, constraint, nullptr);
      initAxis(GridAxis::Rows);
      leaveAdditionalPass();
    }
    return totalTrackSize(columns);
  };
  MinMaxSizes sizes;
  sizes.minSize = columnsTotal(GridSizingConstraint::MinContent);
  sizes.maxSize = gfx::layoutMax(columnsTotal(GridSizingConstraint::MaxContent), sizes.minSize);
  sizes += m_.bsp.inlineSum();
  if (contained) {
    items_.swap(savedItems);
    subgrids_.swap(savedSubgrids);
  }
  return {sizes, dependsOnBlockConstraints_};
}

// --- §11: items in their areas ---------------------------------------------------------------------------------------------

namespace {

// §11.6 baselines of the grid container (after Blink's BaselineAccumulator): of the baseline-sharing group of the first and last
// row with items, if they have one; else of the first and last item in grid order.
class ContainerBaselines {
 public:
  void add(const GridItem& item, std::optional<LayoutUnit> first, std::optional<LayoutUnit> last) {
    const GridArea& a = item.area;
    const auto startsBefore = [](const GridArea& x, const GridArea& y) {
      return x.rows.start != y.rows.start ? x.rows.start < y.rows.start : x.columns.start < y.columns.start;
    };
    const auto endsAfter = [](const GridArea& x, const GridArea& y) {
      return x.rows.end != y.rows.end ? x.rows.end > y.rows.end : x.columns.end >= y.columns.end;
    };
    if (!firstFallback_ || startsBefore(a, firstFallback_->area)) firstFallback_ = Entry{a, first};
    if (!lastFallback_ || endsAfter(a, lastFallback_->area)) lastFallback_ = Entry{a, last};
    firstRow_ = firstRow_ < 0 ? a.rows.start : std::min(firstRow_, a.rows.start);
    lastRow_ = std::max(lastRow_, a.rows.end - 1);
  }
  // `shift` takes the rows to where they are in this fragment.
  std::optional<LayoutUnit> first(const GridAxisState& rows, LayoutUnit shift) const {
    if (firstRow_ < 0) return std::nullopt;
    if (const std::optional<LayoutUnit> major = majorIn(rows, firstRow_)) return *major + shift;
    if (const std::optional<LayoutUnit> minor = minorIn(rows, firstRow_)) return *minor + shift;
    return firstFallback_->baseline;
  }
  std::optional<LayoutUnit> last(const GridAxisState& rows, LayoutUnit shift) const {
    if (lastRow_ < 0) return std::nullopt;
    if (const std::optional<LayoutUnit> minor = minorIn(rows, lastRow_)) return *minor + shift;
    if (const std::optional<LayoutUnit> major = majorIn(rows, lastRow_)) return *major + shift;
    return lastFallback_->baseline;
  }

 private:
  static std::optional<LayoutUnit> majorIn(const GridAxisState& rows, int row) {
    if (static_cast<int>(rows.majorBaselines.size()) != rows.trackCount || row >= rows.trackCount || rows.majorBaselines[row].ascent == LayoutUnit::min()) return std::nullopt;
    return rows.offsets[row] + rows.majorBaselines[row].ascent;
  }
  static std::optional<LayoutUnit> minorIn(const GridAxisState& rows, int row) {
    if (static_cast<int>(rows.minorBaselines.size()) != rows.trackCount || row >= rows.trackCount || rows.minorBaselines[row].descent == LayoutUnit::min()) return std::nullopt;
    return rows.offsets[row] + rows.sizes[row] - rows.minorBaselines[row].descent;
  }
  struct Entry {
    GridArea area;
    std::optional<LayoutUnit> baseline;
  };
  std::optional<Entry> firstFallback_, lastFallback_;
  int firstRow_ = -1, lastRow_ = -1;
};

}  // namespace

void GridNode::placeItems(BoxFragmentBuilder& builder) {
  ContainerBaselines baselines;
  const auto& columns = axis(GridAxis::Columns);
  const auto& rows = axis(GridAxis::Rows);
  // §13: in a fragment, the items of the rows that start in it, and those that broke in the fragment before.
  const LayoutUnit shift = plan_ ? plan_->adjust - plan_->flowStart : LayoutUnit();
  for (GridItem& item : items_) {
    const BlockBreakToken* token = nullptr;
    if (plan_) {
      const auto resumed = std::find_if(plan_->resumed.begin(), plan_->resumed.end(), [&](const auto& r) { return r.first == &item; });
      if (resumed != plan_->resumed.end()) token = resumed->second.get();
      else if (!plan_->holdsRow(item.area.rows.start)) continue;
    }
    const LogicalSize area = {spanSize(GridAxis::Columns, item.area.columns).clampIndefiniteToZero(),
                              spanSize(GridAxis::Rows, item.area.rows).clampIndefiniteToZero()};
    // What goes on from a break starts at the top of the fragment.
    const LogicalOffset areaOffset{item.area.columns.size() > 0 ? columns.offsets[item.area.columns.start] : m_.bsp.inlineStart,
                                   token ? LayoutUnit() : item.area.rows.size() > 0 ? rows.offsets[item.area.rows.start] + shift : m_.bsp.blockStart};
    syncSubgridCache(item, m_.space->cacheSlot());
    const BoxStrut margins = itemMargins(item, area.inlineSize);
    const std::optional<LayoutUnit> fragmentainerOffset =
        itemFragmentainerOffset(item, areaOffset.blockOffset + (token ? LayoutUnit() : margins.blockStart));
    const ConstraintSpace space = itemSpace(item, m_.space->cacheSlot(), area, {kIndefiniteSize, kIndefiniteSize}, fragmentainerOffset);
    const RefPtr<const LayoutResult> result = BlockNode(item.box).layout(space, token);
    const PhysicalBoxFragment& fragment = result->fragment();
    if (plan_ && fragment.breakToken()) plan_->itemTokens.emplace_back(fragment.breakToken());
    const LogicalOffset offset = areaOffset + LogicalOffset{itemOffsetInArea(item, GridAxis::Columns, area, fragment, margins),
                                                            token ? LayoutUnit() : itemOffsetInArea(item, GridAxis::Rows, area, fragment, margins)};
    // CSS Position 3 §3.2: relative positioning goes by the grid area, as the item's containing block.
    const LogicalOffset relative = computeRelativeOffset(*item.style, wd_, area);
    builder.addResult(*result, offset + relative, &margins, relative);
    baselines.add(item, offset.blockOffset + containerBaseline(item, fragment, false), offset.blockOffset + containerBaseline(item, fragment, true));
  }
  setContainerBaselines(builder, baselines.first(rows, shift), baselines.last(rows, shift));
}

// §11.3: an item's offset from the start of its area.
LayoutUnit GridNode::itemOffsetInArea(const GridItem& item, GridAxis a, LogicalSize area, const PhysicalBoxFragment& fragment, const BoxStrut& margins) const {
  const size_t index = axisIndex(a);
  const LayoutUnit areaSize = logicalAlong(area, a), itemSize = logicalAlong(toLogicalSize(fragment.size(), wd_.mode), a);
  const LayoutUnit marginStart = a == GridAxis::Columns ? margins.inlineStart : margins.blockStart;
  const LayoutUnit marginEnd = a == GridAxis::Columns ? margins.inlineEnd : margins.blockEnd;
  LayoutUnit baselineOffset;
  if (item.edge[index] == GridAxisEdge::Baseline) {
    const GridAxisState& st = axis(a);
    const ItemBaseline own = baselineOf(item, a, fragment, margins);
    // Box Alignment 3 §9: the group's baseline, from its side of the area.
    if (own.major) {
      const bool known = static_cast<int>(st.majorBaselines.size()) == st.trackCount && st.majorBaselines[item.span(a).start].ascent != LayoutUnit::min();
      baselineOffset = marginStart + (known ? st.majorBaselines[item.span(a).start].ascent - own.ascent : LayoutUnit());
    } else {
      const bool known = static_cast<int>(st.minorBaselines.size()) == st.trackCount && st.minorBaselines[item.span(a).end - 1].descent != LayoutUnit::min();
      baselineOffset = areaSize - itemSize - marginEnd - (known ? st.minorBaselines[item.span(a).end - 1].descent - own.descent : LayoutUnit());
    }
  }
  return alignmentOffset(areaSize, itemSize, marginStart, marginEnd, item.edge[index], item.safe[index], baselineOffset);
}

// §11.6: an item's baseline from its start in this grid's block axis, as far as it has one along that; else one from its box.
LayoutUnit GridNode::containerBaseline(const GridItem& item, const PhysicalBoxFragment& fragment, bool isLast) const {
  const LayoutUnit size = toLogicalSize(fragment.size(), wd_.mode).blockSize;
  const GridAxisDirection own = gridAxisDirection(item.wd, GridAxis::Rows), mine = gridAxisDirection(wd_, GridAxis::Rows);
  if (own.horizontal == mine.horizontal) {
    if (const std::optional<LayoutUnit> baseline = isLast ? fragment.lastBaseline() : fragment.firstBaseline())
      return own.reversed != mine.reversed ? size - *baseline : *baseline;
  }
  return synthesizedBaseline(wd_, size);
}

void GridNode::setContainerBaselines(BoxFragmentBuilder& builder, std::optional<LayoutUnit> first, std::optional<LayoutUnit> last) const {
  if (style::containFlags(style()).layout) return;
  // An inline-block goes by the last baseline in it, of block containers: of a grid inside, Chrome takes its first.
  builder.setBaselines(first, m_.space->baselineAlgorithmType() == BaselineAlgorithmType::InlineBlock ? first : last);
}

// A measuring pass makes no fragments of its items, it says where the baselines would be from what they measured: laying them
// out for it as well would, in nested grids, take two passes on each level (the Measure slot holds one result).
void GridNode::measureContainerBaselines(BoxFragmentBuilder& builder) {
  if (items_.empty()) return;
  const auto& rows = axis(GridAxis::Rows);
  ContainerBaselines baselines;
  // Those first in grid order have to come in first, for the fallbacks to be theirs.
  const GridItem* first = nullptr;
  const GridItem* last = nullptr;
  for (const GridItem& item : items_) {
    const GridArea& a = item.area;
    if (!first || a.rows.start < first->area.rows.start || (a.rows.start == first->area.rows.start && a.columns.start < first->area.columns.start)) first = &item;
    if (!last || a.rows.end > last->area.rows.end || (a.rows.end == last->area.rows.end && a.columns.end >= last->area.columns.end)) last = &item;
  }
  for (GridItem& item : items_) {
    if (&item != first && &item != last) {
      // No fragment to read a baseline from, but the row it is in has to be counted.
      baselines.add(item, std::nullopt, std::nullopt);
      continue;
    }
    GridSizingItem si;
    si.owner = this;
    si.item = &item;
    si.ownerAxis = GridAxis::Rows;
    si.span = item.area.rows;
    const RefPtr<const LayoutResult> result = measureItem(si);
    const PhysicalBoxFragment& fragment = result->fragment();
    const LogicalSize area{spanSize(GridAxis::Columns, item.area.columns).clampIndefiniteToZero(), spanSize(GridAxis::Rows, item.area.rows).clampIndefiniteToZero()};
    const BoxStrut margins = itemMargins(item, area.inlineSize);
    const LayoutUnit base = item.area.rows.size() > 0 ? rows.offsets[item.area.rows.start] : m_.bsp.blockStart;
    const LayoutUnit offset = base + itemOffsetInArea(item, GridAxis::Rows, area, fragment, margins);
    // No baseline in it: one from the box, which is what it will stretch to.
    const LayoutUnit stretched = (area.blockSize - margins.blockSum()).clampNegativeToZero();
    const bool stretches = item.autoBehavior[1] != AutoSizeBehavior::FitContent && logicalHeightLength(*item.style, LengthKind::Main).isAuto();
    const auto baselineOfItem = [&](bool isLast) {
      if (stretches && !(isLast ? fragment.lastBaseline() : fragment.firstBaseline()) && stretched > toLogicalSize(fragment.size(), wd_.mode).blockSize)
        return synthesizedBaseline(wd_, stretched);
      return containerBaseline(item, fragment, isLast);
    };
    baselines.add(item, offset + baselineOfItem(false), offset + baselineOfItem(true));
  }
  setContainerBaselines(builder, baselines.first(rows, LayoutUnit()), baselines.last(rows, LayoutUnit()));
}

// --- §10.1-§10.2 absolutely positioned boxes --------------------------------------------------------------------------------

// §10.1: the containing block of an out-of-flow box of a grid: its area; lines that are auto or not in the grid give the
// padding edges of the grid.
LogicalRect GridNode::outOfFlowArea(const LayoutBox& child, LogicalSize borderBoxSize) const {
  LogicalRect rect;
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
    const GridAxisState& st = axis(a);
    const bool isColumns = a == GridAxis::Columns;
    LayoutUnit start = isColumns ? m_.borders.inlineStart : m_.borders.blockStart;
    LayoutUnit end = logicalAlong(borderBoxSize, a) - (isColumns ? m_.borders.inlineEnd : m_.borders.blockEnd);
    const GridResolvedLines lines = resolveGridLines(child.style(), a, st.definition);
    if (lines.definite) {
      const int startLine = lines.start + st.startOffset, endLine = lines.end + st.startOffset;
      // A line is where the track after it starts; the last one where the last track that takes room ends. An end line
      // leaves out the gutter before it (with what content alignment adds to it), also next to collapsed tracks.
      if (!placementOf(child.style(), a, true).isAuto() && startLine >= 0 && startLine <= st.trackCount) {
        start = startLine < st.trackCount ? st.offsets[startLine] : st.endOffset;
      }
      if (!placementOf(child.style(), a, false).isAuto() && endLine >= 0 && endLine <= st.trackCount) {
        end = endLine < st.trackCount ? st.offsets[endLine] - (endLine > 0 ? st.fullGutter : LayoutUnit()) : st.endOffset;
      }
    }
    const LayoutUnit size = positiveOrZero(end - start);
    if (isColumns) rect.offset.inlineOffset = start, rect.size.inlineSize = size;
    else rect.offset.blockOffset = plan_ ? plan_->toLocal(start) : start, rect.size.blockSize = size;
  }
  return rect;
}

// CSS Position 3 §4 in a grid area (OutOfFlowLayoutPart only knows the padding box of its container): the insets are from the
// area's edges, auto sizes stretch between two insets, what is left over goes by auto margins or self-alignment.
void GridNode::layoutInArea(BoxFragmentBuilder& builder, const OutOfFlowCandidate& candidate, const LogicalRect& area) {
  LayoutBox* child = candidate.node.box();
  const style::ComputedStyle& s = child->style();
  const WritingDirectionMode childWd(s.writingDirection());
  const bool parallel = childWd.isHorizontal() == wd_.isHorizontal();
  LogicalInsets insets[2];
  LayoutUnit marginStart[2], marginEnd[2];
  LogicalSize availableSize;
  const BoxStrut margins = computeMarginsInContainer(s, area.size.inlineSize, wd_);
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
    const size_t i = axisIndex(a);
    insets[i] = insetsAlong(s, gridAxisDirection(wd_, a), logicalAlong(area.size, a));
    marginStart[i] = a == GridAxis::Columns ? margins.inlineStart : margins.blockStart;
    marginEnd[i] = a == GridAxis::Columns ? margins.inlineEnd : margins.blockEnd;
    const LayoutUnit left = positiveOrZero(logicalAlong(area.size, a) - insets[i].start.value_or(LayoutUnit()) - insets[i].end.value_or(LayoutUnit()));
    (a == GridAxis::Columns ? availableSize.inlineSize : availableSize.blockSize) = left;
  }
  ConstraintSpaceBuilder b(*m_.space, childWd, true);
  b.setAvailableSize(availableSize);
  b.setPercentageResolutionSize(area.size);
  const auto stretches = [&](GridAxis a) { return insets[axisIndex(a)].start && insets[axisIndex(a)].end; };
  const GridAxis childInline = parallel ? GridAxis::Columns : GridAxis::Rows, childBlock = otherAxis(childInline);
  const bool hasRatio = candidate.node.hasAspectRatio();
  const auto autoBehavior = [&](GridAxis a) {
    return stretches(a) && !child->isReplaced() && !(hasRatio && a == childBlock) ? AutoSizeBehavior::StretchImplicit : AutoSizeBehavior::FitContent;
  };
  b.setInlineAutoBehavior(autoBehavior(childInline));
  b.setBlockAutoBehavior(autoBehavior(childBlock));
  const RefPtr<const LayoutResult> result = candidate.node.layout(b.toConstraintSpace());
  const LogicalSize size = toLogicalSize(result->fragment().size(), wd_.mode);
  LogicalOffset offset;
  for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
    const size_t i = axisIndex(a);
    const LayoutUnit areaStart = a == GridAxis::Columns ? area.offset.inlineOffset : area.offset.blockOffset;
    const LayoutUnit areaEnd = areaStart + logicalAlong(area.size, a);
    const LayoutUnit childSize = logicalAlong(size, a);
    const GridAxisDirection d = gridAxisDirection(wd_, a);
    LayoutUnit position;
    if (!insets[i].start && !insets[i].end) {
      // §10.2 static position.
      const LayoutUnit staticOffset = a == GridAxis::Columns ? candidate.staticPosition.offset.inlineOffset : candidate.staticPosition.offset.blockOffset;
      const auto edge = a == GridAxis::Columns
          ? (candidate.staticPosition.edges.inlineEdge == StaticPositionEdges::Inline::Center ? 1 : candidate.staticPosition.edges.inlineEdge == StaticPositionEdges::Inline::End ? 2 : 0)
          : (candidate.staticPosition.edges.blockEdge == StaticPositionEdges::Block::Center ? 1 : candidate.staticPosition.edges.blockEdge == StaticPositionEdges::Block::End ? 2 : 0);
      position = edge == 0 ? staticOffset + marginStart[i]
                           : edge == 1 ? staticOffset - childSize / 2 + (marginStart[i] - marginEnd[i]) / 2
                                       : staticOffset - childSize - marginEnd[i];
    } else if (!insets[i].end) {
      position = areaStart + *insets[i].start + marginStart[i];
    } else if (!insets[i].start) {
      position = areaEnd - *insets[i].end - marginEnd[i] - childSize;
    } else {
      const LayoutUnit freeSpace = logicalAlong(area.size, a) - *insets[i].start - *insets[i].end - marginStart[i] - marginEnd[i] - childSize;
      const LayoutUnit base = areaStart + *insets[i].start + marginStart[i];
      const bool startAuto = (d.reversed ? (d.horizontal ? s.marginRight() : s.marginBottom()) : (d.horizontal ? s.marginLeft() : s.marginTop())).isAuto();
      const bool endAuto = (d.reversed ? (d.horizontal ? s.marginLeft() : s.marginTop()) : (d.horizontal ? s.marginRight() : s.marginBottom())).isAuto();
      if (startAuto || endAuto) {
        // CSS 2.1 §10.3.7: auto margins share what is left when it is positive.
        position = startAuto && endAuto ? base + positiveOrZero(freeSpace) / 2 : startAuto ? base + freeSpace : base;
      } else {
        const style::SelfAlignment alignment = a == GridAxis::Columns ? s.justifySelf() : s.alignSelf();
        using P = style::ItemPosition;
        switch (alignment.position) {
          case P::Center: case P::AnchorCenter: position = base + freeSpace / 2; break;
          case P::End: case P::FlexEnd: position = base + freeSpace; break;
          case P::Left: position = wd_.isLtr() ? base : base + freeSpace; break;
          case P::Right: position = wd_.isLtr() ? base + freeSpace : base; break;
          default: position = base; break;
        }
        if (alignment.overflow == style::OverflowAlignment::Safe && freeSpace < LayoutUnit()) position = base;
      }
    }
    (a == GridAxis::Columns ? offset.inlineOffset : offset.blockOffset) = position;
  }
  child->setStaticPosition(candidate.staticPosition);
  builder.addResult(*result, offset);
}

void GridNode::placeOutOfFlow(BoxFragmentBuilder& builder) {
  const LogicalSize borderBox{m_.inlineSize, blockSize_};
  const LayoutBox* self = box();
  for (LayoutBox* child : outOfFlow_) {
    if (!outOfFlowInThisFragment(*child)) continue;
    const style::ComputedStyle& s = child->style();
    // §10.2: the static position is in the grid's content box. As in Chrome, when the grid is the containing block it is in the
    // containing block instead, the padding box if the box does not place itself.
    LogicalRect rect{m_.bsp.startOffset(), {positiveOrZero(m_.inlineSize - m_.bsp.inlineSum()), positiveOrZero(blockSize_ - m_.bsp.blockSum())}};
    if (child->containingBlock() == self) rect = outOfFlowArea(*child, borderBox);
    StaticPositionEdges edges;
    LogicalOffset offset = rect.offset;
    for (GridAxis a : {GridAxis::Columns, GridAxis::Rows}) {
      // §10.2 with Box Alignment 3 §6: self-alignment says where in that rectangle, `auto` being the grid's *-items here.
      style::SelfAlignment alignment = a == GridAxis::Columns ? s.justifySelf() : s.alignSelf();
      if (alignment.isAuto()) alignment = a == GridAxis::Columns ? style().justifyItems() : style().alignItems();
      using P = style::ItemPosition;
      int edge = 0;  // start
      const GridAxisDirection d = gridAxisDirection(wd_, a);
      switch (alignment.position) {
        case P::Center: case P::AnchorCenter: edge = 1; break;
        case P::End: case P::FlexEnd: case P::LastBaseline: edge = 2; break;
        case P::Left: edge = wd_.isLtr() ? 0 : 2; break;
        case P::Right: edge = wd_.isLtr() ? 2 : 0; break;
        case P::SelfStart: case P::SelfEnd: {
          const WritingDirectionMode own(s.writingDirection());
          const GridAxisDirection o = gridAxisDirection(own, gridAxisDirection(own, GridAxis::Columns).horizontal == d.horizontal ? GridAxis::Columns : GridAxis::Rows);
          edge = (alignment.position == P::SelfStart) == (o.reversed == d.reversed) ? 0 : 2;
          break;
        }
        default: break;
      }
      const LayoutUnit length = logicalAlong(rect.size, a);
      if (a == GridAxis::Columns) {
        edges.inlineEdge = edge == 1 ? StaticPositionEdges::Inline::Center : edge == 2 ? StaticPositionEdges::Inline::End : StaticPositionEdges::Inline::Start;
        offset.inlineOffset += edge == 1 ? length / 2 : edge == 2 ? length : LayoutUnit();
      } else {
        edges.blockEdge = edge == 1 ? StaticPositionEdges::Block::Center : edge == 2 ? StaticPositionEdges::Block::End : StaticPositionEdges::Block::Start;
        offset.blockOffset += edge == 1 ? length / 2 : edge == 2 ? length : LayoutUnit();
      }
    }
    builder.addOutOfFlowChildCandidate(BlockNode(child), offset, edges);
  }
  // §10.1: every out-of-flow box that has this grid as its containing block and places itself in it, child or not, is laid out
  // here: OutOfFlowLayoutPart only has the padding box of a container for it. So is one with a static position at an edge
  // other than the start.
  // CSS Anchor Positioning 1: what is placed by an anchor goes to OutOfFlowLayoutPart, which resolves anchor() and
  // anchor-size() (AnchorEvaluator) against the anchors this grid propagates. Where an inset comes from an anchor, the edge
  // of the containing block it is measured from does not move the box.
  const auto usesAnchors = [](const style::ComputedStyle& cs) {
    for (const style::Length* l : {&cs.left(), &cs.right(), &cs.top(), &cs.bottom(), &cs.width(), &cs.height(), &cs.minWidth(),
                                   &cs.minHeight(), &cs.maxWidth(), &cs.maxHeight()}) {
      if (l->isCalculated() && l->calculation().hasAnchor()) return true;
    }
    return !cs.positionArea().isNone() || cs.positionAnchor().kind == style::PositionAnchor::Kind::Named;
  };
  const auto takesItsArea = [&](const OutOfFlowCandidate& c) {
    const style::ComputedStyle& cs = c.node.style();
    if (c.node.box()->containingBlock() != self || usesAnchors(cs)) return false;
    return hasGridPlacement(cs) || !(c.staticPosition.edges == StaticPositionEdges());
  };
  std::vector<OutOfFlowCandidate> rest;
  std::vector<OutOfFlowCandidate>& candidates = builder.outOfFlowCandidates();
  if (std::none_of(candidates.begin(), candidates.end(), takesItsArea)) return;
  std::vector<OutOfFlowCandidate> all = std::move(candidates);
  candidates.clear();
  for (const OutOfFlowCandidate& c : all) {
    if (takesItsArea(c)) layoutInArea(builder, c, outOfFlowArea(*c.node.box(), borderBox));
    else rest.push_back(c);
  }
  // Laying them out may have added what they pass on.
  candidates.insert(candidates.end(), rest.begin(), rest.end());
}

// --- The result ------------------------------------------------------------------------------------------------------------

std::unique_ptr<GridLayoutData> GridNode::makeLayoutData() const {
  auto data = std::make_unique<GridLayoutData>();
  const GridAxisState& columns = axis(GridAxis::Columns), &rows = axis(GridAxis::Rows);
  const auto usedSizes = [](const std::vector<LayoutUnit>& sizes) {
    std::vector<LayoutUnit> used = sizes;
    for (LayoutUnit& v : used) v = positiveOrZero(v);  // a subgrid's tracks can come out below nothing, with a large gap
    return used;
  };
  data->columnSizes = usedSizes(columns.sizes);
  data->rowSizes = usedSizes(rows.sizes);
  data->columnPositions = columns.offsets;
  data->rowPositions = rows.offsets;
  if (plan_) {
    for (LayoutUnit& v : data->rowPositions) v = plan_->toLocal(v);
  }
  data->columnGap = columns.gutter;
  data->rowGap = rows.gutter;
  data->itemAreas.reserve(items_.size());
  for (const GridItem& item : items_) data->itemAreas.emplace_back(item.area.columns.start, item.area.rows.start);
  return data;
}

// CSS Overflow 3 §2.2, as Chrome has it for a grid: a scroll container can be scrolled to all its tracks and the padding after
// them, content or not. The rest of what counts for the overflow is computed when the fragment is made, so a second builder
// takes the children over when the tracks reach further than that.
RefPtr<const LayoutResult> GridNode::finishResult(BoxFragmentBuilder& builder, const std::function<void(BoxFragmentBuilder&)>& fill) {
  RefPtr<const LayoutResult> result = builder.toBoxFragment();
  const ConstraintSpace& space = *m_.space;
  if (space.cacheSlot() == CacheSlot::Measure || !isScrollContainerAfterPropagation(*box())) return result;
  const GridAxisState& columns = axis(GridAxis::Columns), &rows = axis(GridAxis::Rows);
  const auto extent = [&](const GridAxisState& st, LayoutUnit fallback) -> std::pair<LayoutUnit, LayoutUnit> {
    bool any = false;
    LayoutUnit lo = fallback, hi = fallback;
    for (int i = 0; i < st.trackCount; ++i) {
      if (st.sizes[i] == LayoutUnit() && !st.tracks.empty() && st.tracks[i].isCollapsed) continue;
      if (!any) lo = st.offsets[i];
      hi = st.offsets[i] + st.sizes[i];
      any = true;
    }
    return {lo, hi};
  };
  const auto [inlineStart, inlineEnd] = extent(columns, m_.bsp.inlineStart);
  const auto [blockStart, blockEnd] = extent(rows, m_.bsp.blockStart);
  // What cannot be scrolled to, before the origin, does not count.
  const LayoutUnit left = gfx::layoutMax(inlineStart - m_.padding.inlineStart, m_.borders.inlineStart);
  const LayoutUnit top = gfx::layoutMax(blockStart - m_.padding.blockStart, m_.borders.blockStart);
  const LayoutUnit right = inlineEnd + m_.padding.inlineEnd, bottom = blockEnd + m_.padding.blockEnd;
  const LogicalRect tracks{{left, top}, {positiveOrZero(right - left), positiveOrZero(bottom - top)}};
  const PhysicalSize size = result->fragment().size();
  const WritingModeConverter converter(wd_, size);
  PhysicalRect overflow = result->fragment().scrollableOverflow();
  const PhysicalRect before = overflow;
  overflow.uniteEvenIfEmpty(converter.toPhysical(tracks));
  if (overflow == before) return result;
  BoxFragmentBuilder second(node_, space, wd_);
  fill(second);
  second.setBaselines(result->fragment().firstBaseline(), result->fragment().lastBaseline());
  second.setExtensionData(makeLayoutData());
  for (const PhysicalFragmentLink& link : result->fragment().children())
    second.addChild(link.fragment, converter.toLogical(link.offset, link.fragment->size()));
  second.setScrollableOverflow(overflow);
  const RefPtr<const LayoutResult> fresh = second.toBoxFragment();
  return LayoutResult::cloneWithFragment(*result, *fresh, result->outOfFlowDescendants());
}

RefPtr<const LayoutResult> GridNode::layout(const BlockBreakToken* token) {
  const ConstraintSpace& space = *m_.space;
  LayoutUnit intrinsicBlockSize;
  // §13: the tracks are sized for the unfragmented grid; fragments after the first go by what the first found.
  const bool fragmenting = fragments();
  if (!fragmenting || !restoreFragmentGeometry(token, &intrinsicBlockSize)) {
    computeGeometry(&intrinsicBlockSize);
    if (fragmenting) storeFragmentGeometry(intrinsicBlockSize);
  }
  plan_.reset();
  const auto fill = [&](BoxFragmentBuilder& b) {
    b.setBorders(m_.borders);
    b.setPadding(m_.padding);
    b.setScrollbars(m_.scrollbars);
    b.setInlineSize(m_.inlineSize);
    b.setFragmentBlockSize(blockSize_);
    b.setIntrinsicBlockSize(intrinsicBlockSize);
    b.setBfcLineOffset(space.bfcOffset().lineOffset);
    b.setBfcBlockOffset(space.bfcOffset().blockOffset);
    // CSS Fragmentation 3 §4.4: a grid that does not break (a scroll container, say) is one piece.
    if (involvedInBlockFragmentation(space) && !fragmenting) b.setIsMonolithic(true);
    const style::ComputedStyle& s = style();
    // Whether another block size around the grid changes this result (BlockNode::layout).
    if (hasPercentOrStretch(logicalHeightLength(s, LengthKind::Main)) || hasPercentOrStretch(logicalHeightLength(s, LengthKind::Min)) ||
        hasPercentOrStretch(logicalHeightLength(s, LengthKind::Max))) {
      b.setHasDescendantThatDependsOnPercentageBlockSize();
    }
  };
  BoxFragmentBuilder builder(node_, space, wd_);
  fill(builder);
  if (space.cacheSlot() == CacheSlot::Measure) {
    measureContainerBaselines(builder);
    return builder.toBoxFragment();
  }
  finalizeBaselines(GridAxis::Columns);
  finalizeBaselines(GridAxis::Rows);
  if (fragmenting) planFragment(token);
  placeItems(builder);
  placeOutOfFlow(builder);
  if (plan_) finishFragment(builder, intrinsicBlockSize);
  builder.setExtensionData(makeLayoutData());
  return finishResult(builder, fill);
}

// --- Entry points ----------------------------------------------------------------------------------------------------------

RefPtr<const LayoutResult> layoutGrid(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  if (GridNode* found = gridBoxData(*node.box())->subgridNode) {
    // A subgrid: its parent's tree holds it, with the tracks it shares (§9).
    GridNode& subgrid = *found;
    const GridNode::Metrics saved = subgrid.metrics();
    subgrid.setSpace(space, GridNode::SpaceMode::Layout);
    RefPtr<const LayoutResult> result = subgrid.layout();
    subgrid.metrics() = saved;
    return result;
  }
  GridBoxData* data = gridBoxData(*node.box());
  const bool measures = space.cacheSlot() == CacheSlot::Measure;
  if (node.box()->selfOrDescendantNeedsLayout()) {
    data->measures[0] = data->measures[1] = nullptr;
  } else if (measures) {
    for (const RefPtr<const LayoutResult>& entry : data->measures) {
      if (entry && entry->constraintSpace() == space) return entry;
    }
  }
  GridNode root(node, nullptr, nullptr);
  root.setSpace(space, GridNode::SpaceMode::Layout);
  root.build();
  RefPtr<const LayoutResult> result = root.layout(token);
  if (measures && result->status() == LayoutResult::Status::Success) {
    data->measures[data->nextMeasure] = result;
    data->nextMeasure = 1 - data->nextMeasure;
  }
  return result;
}

MinMaxSizesResult computeMinMaxSizesGrid(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  if (GridNode* found = gridBoxData(*node.box())->subgridNode) {
    GridNode& subgrid = *found;
    const GridNode::Metrics saved = subgrid.metrics();
    subgrid.setSpace(space, GridNode::SpaceMode::Intrinsic);
    const MinMaxSizesResult result = subgrid.computeIntrinsicSizes();
    subgrid.metrics() = saved;
    return result;
  }
  // BlockNode keeps what does not go by the block size. An entry here is good as long as the box has any: dirty intrinsic sizes
  // clear that. Other types than Content are not asked for by anyone here.
  LayoutBox* box = node.box();
  GridBoxData* data = gridBoxData(*box);
  const BoxStrut bp = computeBorders(space, node) + computePadding(space, node.style());
  const LayoutUnit availableBlock = space.availableSize().blockSize;
  GridBoxData::IntrinsicEntry& entry = data->intrinsic[availableBlock == kIndefiniteSize ? 0 : 1];
  if (type == MinMaxSizesType::Content && box->cachedMinMaxSizes(type) && entry.valid && entry.availableBlock == availableBlock &&
      entry.percentBlock == space.percentageResolutionSize().blockSize && entry.isFixedBlock == space.isFixedBlockSize() &&
      entry.blockAuto == space.blockAutoBehavior()) {
    MinMaxSizesResult cached = entry.contents;
    cached.sizes += bp.inlineSum();
    return cached;
  }
  GridNode root(node, nullptr, nullptr);
  root.setSpace(space, GridNode::SpaceMode::Intrinsic);
  root.build();
  const MinMaxSizesResult result = root.computeIntrinsicSizes();
  if (type == MinMaxSizesType::Content) {
    entry = {true, availableBlock, space.percentageResolutionSize().blockSize, space.isFixedBlockSize(), space.blockAutoBehavior(), result};
    entry.contents.sizes += -bp.inlineSum();
  }
  return result;
}

}  // namespace web::layout
