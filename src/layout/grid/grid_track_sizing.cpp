// CSS Grid 2 §12 the track sizing algorithm, after Blink's GridLayoutAlgorithm::ComputeUsedTrackSizes. Tracks are sized one by
// one here where Blink groups them into sets; the arithmetic per track is the same, down to the LayoutUnit rounding of
// shares. Owned by layout-grid.
#include <algorithm>
#include <cmath>
#include <limits>

#include "layout/grid/grid_node.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

using Contribution = GridContribution;

struct GridTrackShare {
  GridTrack* track;
  double ratio;
  bool canGrowBeyondLimit;
};

LayoutUnit affectedSize(const GridTrack& t, Contribution type) {
  switch (type) {
    case Contribution::IntrinsicMinimums: case Contribution::ContentBasedMinimums: case Contribution::MaxContentMinimums:
      return t.baseSize;
    default:
      return t.growthLimit == kIndefiniteSize ? t.baseSize : t.growthLimit;  // §12.5: infinity counts as the base size
  }
}

bool isContributionApplied(const GridTrack& t, Contribution type) {
  switch (type) {
    case Contribution::IntrinsicMinimums: return t.hasIntrinsicMin();
    case Contribution::ContentBasedMinimums: return t.hasMinOrMaxContentMin();
    case Contribution::MaxContentMinimums: return t.hasMaxContentMin();
    case Contribution::IntrinsicMaximums: return t.hasIntrinsicMax();
    case Contribution::MaxContentMaximums: return t.hasMaxContentOrAutoMax();
    case Contribution::FreeSpace: return true;
  }
  return false;
}

// §12.5.1: what takes the space left after all reached their limits.
bool growsBeyondLimit(const GridTrack& t, Contribution type) {
  switch (type) {
    case Contribution::IntrinsicMinimums: case Contribution::ContentBasedMinimums: return t.hasIntrinsicMax();
    case Contribution::MaxContentMinimums: return t.hasMaxContentOrAutoMax();
    default: return false;
  }
}

bool isForGrowthLimits(Contribution type) {
  return type == Contribution::IntrinsicMaximums || type == Contribution::MaxContentMaximums;
}

// The room a track has before its limit; kIndefiniteSize is none reached ever. A fit-content() track has a max-content
// maximum up to its argument, and from there on a fixed one (§7.2.3.1).
LayoutUnit growthPotential(const GridTrack& t, Contribution type, bool enforceInfinitelyGrowable = true) {
  switch (type) {
    case Contribution::IntrinsicMinimums: case Contribution::ContentBasedMinimums: case Contribution::MaxContentMinimums:
      if (t.growthLimit == kIndefiniteSize) return kIndefiniteSize;
      return (t.growthLimit - (t.baseSize + t.itemIncurredIncrease)).clampNegativeToZero();
    case Contribution::IntrinsicMaximums: case Contribution::MaxContentMaximums:
      if (enforceInfinitelyGrowable && t.growthLimit != kIndefiniteSize && !t.infinitelyGrowable) return LayoutUnit();
      if (t.fitContentLimit != kIndefiniteSize) return (t.fitContentLimit - affectedSize(t, type) - t.itemIncurredIncrease).clampNegativeToZero();
      return kIndefiniteSize;
    case Contribution::FreeSpace:
      return (t.growthLimit - t.baseSize).clampNegativeToZero();
  }
  return LayoutUnit();
}

// §12.5.1 distributing extra space across spanned tracks, as item-incurred increases. `grow` holds the tracks with their share
// of the space (1 each, or by flex factor); those marked canGrowBeyondLimit also take what is left when all have hit their limits.
void distributeExtraSpace(LayoutUnit extraSpace, Contribution type, std::vector<GridTrackShare>& grow) {
  if (extraSpace == kIndefiniteSize) {
    // Only §12.6 with infinite free space gets here: everything fills up to its limit.
    for (const GridTrackShare& s : grow) s.track->itemIncurredIncrease = growthPotential(*s.track, type);
    return;
  }
  double ratioSum = 0;
  for (const GridTrackShare& s : grow) {
    s.track->itemIncurredIncrease = LayoutUnit();
    if (growthPotential(*s.track, type) != LayoutUnit()) ratioSum += s.ratio;
  }
  LayoutUnit extra = extraSpace;
  const auto takeShare = [&](double ratio, LayoutUnit potential) {
    if (potential == LayoutUnit() || ratioSum <= 0) return LayoutUnit();
    LayoutUnit share = ratio >= ratioSum ? extra
                                         : LayoutUnit::fromRawValue(static_cast<int32_t>(static_cast<double>(extra.rawValue()) * ratio / ratioSum));
    if (potential != kIndefiniteSize) share = gfx::layoutMin(share, potential);
    ratioSum -= ratio;
    extra -= share;
    return share;
  };
  if (ratioSum > 0 || isForGrowthLimits(type)) {
    // Smallest room per share first, so that what one track cannot take goes to the others. All without a limit is the usual
    // case, and then there is nothing to sort.
    const auto hasLimit = [type](const GridTrackShare& s) { return growthPotential(*s.track, type, false) != kIndefiniteSize; };
    if (std::any_of(grow.begin(), grow.end(), hasLimit)) {
      std::stable_sort(grow.begin(), grow.end(), [type](const GridTrackShare& a, const GridTrackShare& b) {
        const LayoutUnit pa = growthPotential(*a.track, type, false), pb = growthPotential(*b.track, type, false);
        if (pa == kIndefiniteSize || pb == kIndefiniteSize) return pa != kIndefiniteSize && pb == kIndefiniteSize;
        return static_cast<double>(pa.rawValue()) * b.ratio < static_cast<double>(pb.rawValue()) * a.ratio;
      });
    }
    for (const GridTrackShare& s : grow) {
      if (ratioSum <= 0) break;
      s.track->itemIncurredIncrease = takeShare(s.ratio, growthPotential(*s.track, type));
    }
  }
  if (extra > LayoutUnit()) {
    const auto beyondPotential = [type](const GridTrack& t) -> LayoutUnit {
      if (!isForGrowthLimits(type) || t.fitContentLimit == kIndefiniteSize) return kIndefiniteSize;
      return (t.fitContentLimit - (affectedSize(t, type) + t.itemIncurredIncrease)).clampNegativeToZero();
    };
    ratioSum = 0;
    for (const GridTrackShare& s : grow) {
      if (s.canGrowBeyondLimit && beyondPotential(*s.track) != LayoutUnit()) ratioSum += s.ratio;
    }
    for (const GridTrackShare& s : grow) {
      if (ratioSum <= 0) break;
      if (s.canGrowBeyondLimit) s.track->itemIncurredIncrease += takeShare(s.ratio, beyondPotential(*s.track));
    }
  }
}

}  // namespace

// --- §12.4 initialize track sizes ------------------------------------------------------------------------------------------

void GridNode::initTracks(GridAxis a) {
  GridAxisState& st = axis(a);
  const LayoutUnit base = available(a);
  const bool indefinite = base == kIndefiniteSize;
  const LayoutUnit percentBase = indefinite ? LayoutUnit() : base;
  st.tracks.assign(st.trackCount, GridTrack());
  using Kind = GridTrack::Kind;
  for (int i = 0; i < st.trackCount; ++i) {
    GridTrack& t = st.tracks[i];
    const int untranslated = i - st.startOffset;
    // §7.2.3.2: an empty track of auto-fit collapses: a fixed size of 0, and no gutters on it.
    if (st.definition.isAutoFitTrack(untranslated) && !st.occupied[i]) {
      t.isCollapsed = true;
      t.minKind = t.maxKind = Kind::Length;
      t.growthLimit = LayoutUnit();
      continue;
    }
    const style::GridTrackSize& def = st.definition.trackDefinition(untranslated);
    t.minKind = def.min.kind == Kind::Flex ? Kind::Auto : def.min.kind;
    t.maxKind = def.max.kind;
    // §7.2.1: a percentage of an indefinite size behaves as auto (in its fit-content() form, as the whole function).
    if (t.minKind == Kind::Length && indefinite && def.min.length.hasPercent()) t.minKind = Kind::Auto;
    if (t.maxKind == Kind::Length && indefinite && def.max.length.hasPercent()) t.maxKind = Kind::Auto;
    if (def.isFitContent()) {
      if (!(indefinite && def.fitContentLimit.hasPercent()) && def.fitContentLimit.isSpecified()) {
        t.isFitContent = true;
        t.fitContentLimit = def.fitContentLimit.resolve(percentBase).clampNegativeToZero();
      }
    }
    if (t.maxKind == Kind::Flex) t.flexFactor = def.max.flex;
    if (t.minKind == Kind::Length) t.baseSize = def.min.length.resolve(percentBase).clampNegativeToZero();
    if (t.maxKind == Kind::Length) {
      t.growthLimit = def.max.length.resolve(percentBase).clampNegativeToZero();
      if (t.growthLimit < t.baseSize) t.growthLimit = t.baseSize;
    }
  }
}

// What the tracks are known to be before they are sized: their fixed maximums. Items measured against them see those.
void GridNode::cacheInitialGeometry(GridAxis a) {
  GridAxisState& st = axis(a);
  st.offsets.resize(st.trackCount);
  st.sizes.resize(st.trackCount);
  st.lastIndefinite.resize(st.trackCount);
  LayoutUnit position = bspStart(a);
  st.fullGutter = st.gutter;
  int lastIndefinite = -1;
  for (int i = 0; i < st.trackCount; ++i) {
    const GridTrack& t = st.tracks[i];
    st.offsets[i] = position;
    st.sizes[i] = t.growthLimit;
    if (t.growthLimit == kIndefiniteSize) lastIndefinite = i;
    else position += t.growthLimit;
    st.lastIndefinite[i] = lastIndefinite;
    if (!t.isCollapsed) position += st.gutter;
  }
  st.endOffset = position;
}

int GridNode::nonCollapsedTrackCount(const GridAxisState& st) const {
  int count = 0;
  for (const GridTrack& t : st.tracks) count += t.isCollapsed ? 0 : 1;
  return count;
}

LayoutUnit GridNode::totalTrackSize(const GridAxisState& st) const {
  LayoutUnit total;
  int count = 0;
  for (const GridTrack& t : st.tracks) {
    if (t.isCollapsed) continue;
    total += t.baseSize;
    ++count;
  }
  return count > 1 ? total + st.gutter * (count - 1) : total;
}

// §12.1 step 5: the tracks are aligned within the grid container by align-content and justify-content (Box Alignment 3 §5).
void GridNode::cacheFinalGeometry(GridAxis a, GridSizingConstraint constraint) {
  GridAxisState& st = axis(a);
  LayoutUnit start = bspStart(a), distribution;
  const LayoutUnit containerSize = available(a);
  const int count = nonCollapsedTrackCount(st);
  if (containerSize != kIndefiniteSize && (constraint == GridSizingConstraint::Layout || a == GridAxis::Rows)) {
    const style::ContentAlignment& alignment = a == GridAxis::Columns ? style().justifyContent() : style().alignContent();
    LayoutUnit freeSpace = containerSize - totalTrackSize(st);
    if (alignment.overflow == style::OverflowAlignment::Safe) freeSpace = freeSpace.clampNegativeToZero();
    using D = style::ContentDistribution;
    using P = style::ContentPosition;
    switch (alignment.distribution) {
      case D::SpaceAround:
        // The fallback alignment of the distributions is `safe center` or `start` (§5.3): nothing to distribute, no shift.
        if (freeSpace > LayoutUnit() && count > 0) {
          distribution = freeSpace / count;
          start += distribution / 2;
        }
        break;
      case D::SpaceBetween:
        if (freeSpace > LayoutUnit() && count > 1) distribution = freeSpace / (count - 1);
        break;
      case D::SpaceEvenly:
        if (freeSpace > LayoutUnit() && count > 0) {
          distribution = freeSpace / (count + 1);
          start += distribution;
        }
        break;
      default:
        switch (alignment.position) {
          case P::Center: start += freeSpace / 2; break;
          case P::End: case P::FlexEnd: start += freeSpace; break;
          case P::Left: if (!wd_.isLtr()) start += freeSpace; break;
          case P::Right: if (wd_.isLtr()) start += freeSpace; break;
          default: break;
        }
        break;
    }
  }
  st.offsets.resize(st.trackCount);
  st.sizes.resize(st.trackCount);
  st.lastIndefinite.assign(st.trackCount, -1);
  st.fullGutter = st.gutter + distribution;
  LayoutUnit position = start;
  for (int i = 0; i < st.trackCount; ++i) {
    const GridTrack& t = st.tracks[i];
    st.offsets[i] = position;
    st.sizes[i] = t.isCollapsed ? LayoutUnit() : t.baseSize;
    position += st.sizes[i];
    if (!t.isCollapsed) position += st.fullGutter;
  }
  st.endOffset = count > 0 ? position - st.fullGutter : position;
}

// §9: a subgrid's tracks in a subgridded axis are the parent's. Its margin, border and padding take their room at the
// edges, the half of a gap difference at the lines inside.
void GridNode::deriveGeometryFromParent(GridAxis own) {
  GridAxisState& st = axis(own);
  const GridAxis parentAxis = parentAxisFor(own);
  const GridAxisState& from = parent_->axis(parentAxis);
  const GridSpan span = parentItem_->span(parentAxis);
  const bool reversed = isReversedAgainstParent(own);
  const int n = st.trackCount;
  st.offsets.assign(n, LayoutUnit());
  st.sizes.assign(n, kIndefiniteSize);
  st.lastIndefinite.assign(n, -1);
  if (from.hasBaselineItems) {
    st.majorBaselines.assign(n, {LayoutUnit::min(), LayoutUnit::min()});
    st.minorBaselines.assign(n, {LayoutUnit::min(), LayoutUnit::min()});
  }
  st.fullGutter = from.fullGutter + st.gutter - from.gutter;
  st.endOffset = bspStart(own);
  if (!from.hasGeometry() || span.end > from.trackCount || span.size() != n) {
    for (int i = 0; i < n; ++i) st.lastIndefinite[i] = i;
    return;
  }
  // The difference goes by the parent's gap as it stands, with what content alignment adds to it.
  const LayoutUnit halfDelta = (st.gutter - from.fullGutter) / 2;
  const LayoutUnit startEdge = subgridStartEdge(own), endEdge = subgridEndEdge(own);
  const LayoutUnit marginStart = startEdge - bspStart(own);
  const LayoutUnit areaStart = from.offsets[span.start];
  const auto isIndefinite = [&](int track) { return from.lastIndefinite[track] == track; };
  const LayoutUnit areaEnd = from.offsets[span.end - 1] + (isIndefinite(span.end - 1) ? LayoutUnit() : from.sizes[span.end - 1]);
  int lastIndefinite = -1;
  for (int k = 0; k < n; ++k) {
    const int p = reversed ? span.end - 1 - k : span.start + k;
    const LayoutUnit size = from.sizes[p];
    if (isIndefinite(p)) {
      lastIndefinite = k;
    } else {
      const LayoutUnit trackStart = reversed ? areaEnd - (from.offsets[p] + size) : from.offsets[p] - areaStart;
      const LayoutUnit start = trackStart + (k == 0 ? startEdge : halfDelta);
      const LayoutUnit end = trackStart + size - (k == n - 1 ? endEdge : halfDelta);
      st.offsets[k] = start - marginStart;
      // Below nothing when the gap takes more than the track has: a span still comes out as the distance between its lines.
      st.sizes[k] = end - start;
      if (static_cast<int>(from.majorBaselines.size()) == from.trackCount && from.hasBaselineItems) {
        FontHeight major = reversed ? from.minorBaselines[p] : from.majorBaselines[p];
        FontHeight minor = reversed ? from.majorBaselines[p] : from.minorBaselines[p];
        if (reversed) { std::swap(major.ascent, major.descent); std::swap(minor.ascent, minor.descent); }
        const LayoutUnit startShift = k == 0 ? startEdge : halfDelta, endShift = k == n - 1 ? endEdge : halfDelta;
        if (major.ascent != LayoutUnit::min()) st.majorBaselines[k] = {major.ascent - startShift, major.descent - endShift};
        if (minor.ascent != LayoutUnit::min()) st.minorBaselines[k] = {minor.ascent - startShift, minor.descent - endShift};
      }
    }
    st.lastIndefinite[k] = lastIndefinite;
  }
  if (n > 0 && lastIndefinite < 0) st.endOffset = st.offsets[n - 1] + st.sizes[n - 1];
}

LayoutUnit GridNode::determineFreeSpace(GridAxis a, GridSizingConstraint constraint) const {
  // CSS Sizing 3 §5: min-content and max-content block sizes are the size of the content after layout.
  if (a == GridAxis::Rows) constraint = GridSizingConstraint::Layout;
  switch (constraint) {
    case GridSizingConstraint::Layout: {
      const LayoutUnit size = available(a);
      if (size == kIndefiniteSize) return kIndefiniteSize;
      return (size - totalTrackSize(axis(a))).clampNegativeToZero();
    }
    case GridSizingConstraint::MaxContent: return kIndefiniteSize;  // §12.2: infinite
    case GridSizingConstraint::MinContent: return LayoutUnit();     // §12.2: zero
  }
  return LayoutUnit();
}

// --- The algorithm ---------------------------------------------------------------------------------------------------------

void GridNode::sizeTracks(GridAxis a, GridSizingConstraint constraint, bool* needsAdditionalPass) {
  std::vector<GridSizingItem> items = collectSizingItems(a);
  GridAxisState& st = axis(a);
  st.hasBaselineItems = false;
  for (const GridSizingItem& si : items) st.hasBaselineItems = st.hasBaselineItems || (si.item && si.item->isBaselineAligned(si.ownerAxis));
  if (st.hasBaselineItems) computeBaselines(a, items, false);
  resolveIntrinsicTrackSizes(a, constraint, items);
  maximizeTracks(a, constraint);
  expandFlexibleTracks(a, constraint, items);
  stretchAutoTracks(a, constraint);
  // §12.1 steps 3 and 4: contributions along the inline axis that said they go by the block size get measured again with the rows
  // known. As in Chrome, not for what is in a subgrid.
  if (needsAdditionalPass && a == GridAxis::Columns) {
    for (const GridSizingItem& si : items) {
      if (si.dependsOnRows && si.owner == this) *needsAdditionalPass = true;
    }
  }
}

// Box Alignment 3 §9: baseline-sharing groups, per first and last track of what the items span. Measured before the
// tracks are sized: baseline-aligned items do not stretch in this axis, so the size of the area does not matter to them.
void GridNode::computeBaselines(GridAxis a, std::vector<GridSizingItem>& items, bool isFinal) {
  GridAxisState& st = axis(a);
  const FontHeight none{LayoutUnit::min(), LayoutUnit::min()};
  st.majorBaselines.assign(st.trackCount, none);
  st.minorBaselines.assign(st.trackCount, none);
  for (GridSizingItem& si : items) {
    if (!si.item || !si.item->isBaselineAligned(si.ownerAxis)) continue;
    const GridNode::ItemBaseline b = si.owner->measuredBaseline(si, isFinal);
    FontHeight& group = b.major ? st.majorBaselines[si.span.start] : st.minorBaselines[si.span.end - 1];
    group.ascent = gfx::layoutMax(group.ascent, b.ascent);
    group.descent = gfx::layoutMax(group.descent, b.descent);
  }
}

// Once the tracks are final items are measured again for their baselines, as they will be laid out: what they do in their area
// (percentages of it, for one) may have moved them.
void GridNode::finalizeBaselines(GridAxis a) {
  GridAxisState& st = axis(a);
  if (st.isSubgridded() || !st.hasBaselineItems) return;
  std::vector<GridSizingItem> items = collectSizingItems(a);
  computeBaselines(a, items, true);
}

// §12.5.
void GridNode::resolveIntrinsicTrackSizes(GridAxis a, GridSizingConstraint constraint, std::vector<GridSizingItem>& items) {
  GridAxisState& st = axis(a);
  // Step 1 is in the contributions: baseline-aligned items count with their shim. Steps 2 and 3 are one thing with spans of
  // 1, then 2, ... and step 4 takes all that cross a flexible track together, last.
  std::vector<GridSizingItem*> order;
  order.reserve(items.size());
  for (GridSizingItem& si : items) {
    if (si.spansIntrinsic) order.push_back(&si);
  }
  std::stable_sort(order.begin(), order.end(), [](const GridSizingItem* x, const GridSizingItem* y) {
    if (x->spansFlex || y->spansFlex) return !x->spansFlex && y->spansFlex;
    return x->span.size() < y->span.size();
  });
  const auto runGroup = [&](GridSizingItem** begin, GridSizingItem** end, bool spanningFlex) {
    accommodateItems(a, Contribution::IntrinsicMinimums, begin, end, spanningFlex, constraint);
    accommodateItems(a, Contribution::ContentBasedMinimums, begin, end, spanningFlex, constraint);
    accommodateItems(a, Contribution::MaxContentMinimums, begin, end, spanningFlex, constraint);
    accommodateItems(a, Contribution::IntrinsicMaximums, begin, end, spanningFlex, constraint);
    accommodateItems(a, Contribution::MaxContentMaximums, begin, end, spanningFlex, constraint);
  };
  GridSizingItem** const data = order.data();
  size_t begin = 0;
  const size_t count = order.size();
  while (begin < count && !data[begin]->spansFlex) {
    size_t end = begin + 1;
    while (end < count && !data[end]->spansFlex && data[end]->span.size() == data[begin]->span.size()) ++end;
    runGroup(data + begin, data + end, false);
    begin = end;
  }
  if (begin < count) runGroup(data + begin, data + count, true);
  // Step 5: what still has an infinite growth limit takes its base size as one.
  for (GridTrack& t : st.tracks) {
    if (t.growthLimit == kIndefiniteSize) t.growthLimit = t.baseSize;
    t.infinitelyGrowable = false;
  }
}

// §12.5 step 3's sub-steps: every item of the group may raise the affected size of the tracks it crosses, all from the same
// starting sizes (the planned increase); the largest counts.
void GridNode::accommodateItems(GridAxis a, GridContribution type, GridSizingItem** begin, GridSizingItem** end, bool spanningFlex,
                                GridSizingConstraint constraint) {
  GridAxisState& st = axis(a);
  std::vector<GridTrack*> touched;
  std::vector<GridTrackShare> grow;
  for (GridSizingItem** it = begin; it != end; ++it) {
    GridSizingItem& si = **it;
    // The edge of a subgrid raises base sizes only: its track stays open to what spans it, as one without any item (§12.5.1).
    if (!si.item && type != Contribution::IntrinsicMinimums) continue;
    grow.clear();
    LayoutUnit spanned = st.gutter * (si.span.size() - 1);
    double flexSum = 0;
    bool anyBeyond = false;
    for (int i = si.span.start; i < si.span.end; ++i) {
      GridTrack& t = st.tracks[i];
      spanned += affectedSize(t, type);
      if (t.isCollapsed) spanned -= st.gutter;
      if (spanningFlex && !t.hasFlexMax()) continue;  // §12.5 step 4: only flexible tracks take anything
      if (!isContributionApplied(t, type)) continue;
      if (t.plannedIncrease == kIndefiniteSize) {
        t.plannedIncrease = LayoutUnit();
        touched.push_back(&t);
      }
      const bool beyond = growsBeyondLimit(t, type);
      grow.push_back({&t, 1.0, beyond});
      anyBeyond = anyBeyond || beyond;
      flexSum += t.flexFactor;
    }
    if (grow.empty()) continue;
    const LayoutUnit extra = si.owner->contribution(si, type, constraint, st) - spanned;
    if (extra <= LayoutUnit()) continue;
    // All affected tracks go beyond their limits when none is singled out for that.
    if (!anyBeyond) {
      for (GridTrackShare& s : grow) s.canGrowBeyondLimit = true;
    }
    if (spanningFlex) {
      // §12.5 step 4: by the flex factors when they add up to 1 or more; less than that goes by them and the rest equally.
      const double even = flexSum >= 1 ? 0 : (1 - flexSum) / static_cast<double>(grow.size());
      for (GridTrackShare& s : grow) s.ratio = s.track->flexFactor + even;
    }
    distributeExtraSpace(extra, type, grow);
    for (const GridTrackShare& s : grow) s.track->plannedIncrease = gfx::layoutMax(s.track->plannedIncrease, s.track->itemIncurredIncrease);
  }
  for (GridTrack* t : touched) {
    switch (type) {
      case Contribution::IntrinsicMinimums: case Contribution::ContentBasedMinimums: case Contribution::MaxContentMinimums:
        t->increaseBaseSize(t->baseSize + t->plannedIncrease);
        break;
      case Contribution::IntrinsicMaximums:
        // §12.5 step 3.5: an infinite growth limit that has become finite may still take what max-content contributions need.
        t->infinitelyGrowable = t->growthLimit == kIndefiniteSize;
        t->growthLimit = affectedSize(*t, type) + t->plannedIncrease;
        break;
      case Contribution::MaxContentMaximums:
        t->infinitelyGrowable = false;
        t->growthLimit = affectedSize(*t, type) + t->plannedIncrease;
        break;
      default: break;
    }
    t->plannedIncrease = kIndefiniteSize;
  }
}

// §12.6.
void GridNode::maximizeTracks(GridAxis a, GridSizingConstraint constraint) {
  const LayoutUnit freeSpace = determineFreeSpace(a, constraint);
  if (freeSpace == LayoutUnit()) return;
  GridAxisState& st = axis(a);
  std::vector<GridTrackShare> grow;
  grow.reserve(st.tracks.size());
  for (GridTrack& t : st.tracks) grow.push_back({&t, 1.0, false});
  if (grow.empty()) return;
  distributeExtraSpace(freeSpace, Contribution::FreeSpace, grow);
  for (const GridTrackShare& s : grow) s.track->increaseBaseSize(s.track->baseSize + s.track->itemIncurredIncrease);
}

// §12.7.
void GridNode::expandFlexibleTracks(GridAxis a, GridSizingConstraint constraint, std::vector<GridSizingItem>& items) {
  GridAxisState& st = axis(a);
  bool anyFlexible = false;
  for (const GridTrack& t : st.tracks) anyFlexible = anyFlexible || t.hasFlexMax();
  if (!anyFlexible) return;
  const LayoutUnit freeSpace = determineFreeSpace(a, constraint);
  // §12.7: with no free space, or under a min-content constraint, the used flex fraction is zero.
  if (freeSpace == LayoutUnit()) return;

  // §12.7.1 find the size of an fr, in LayoutUnit raw values.
  std::vector<GridTrack*> flexible;
  const auto findFrSize = [&](int begin, int end, LayoutUnit spaceToFill) -> double {
    double leftover = spaceToFill.rawValue();
    double flexSum = 0;
    flexible.clear();
    int count = 0;
    for (int i = begin; i < end; ++i) {
      GridTrack& t = st.tracks[i];
      if (t.isCollapsed) continue;
      ++count;
      if (t.hasFlexMax() && t.flexFactor > 0) {
        flexSum += t.flexFactor;
        flexible.push_back(&t);
      } else {
        leftover -= t.baseSize.rawValue();
      }
    }
    leftover -= static_cast<double>(st.gutter.rawValue()) * std::max(count - 1, 0);
    if (leftover < 0 || flexible.empty()) return 0;
    // A track whose base size is more than its share counts as inflexible; those with the largest base size per fr first.
    std::stable_sort(flexible.begin(), flexible.end(), [](const GridTrack* x, const GridTrack* y) {
      return static_cast<double>(x->baseSize.rawValue()) * y->flexFactor > static_cast<double>(y->baseSize.rawValue()) * x->flexFactor;
    });
    for (GridTrack* t : flexible) {
      const double hypothetical = leftover / std::max(flexSum, 1.0);
      if (hypothetical * t->flexFactor >= t->baseSize.rawValue()) break;
      leftover -= t->baseSize.rawValue();
      flexSum -= t->flexFactor;
    }
    return std::max(leftover, 0.0) / std::max(flexSum, 1.0);
  };

  double frSize = 0;
  if (freeSpace != kIndefiniteSize) {
    frSize = findFrSize(0, st.trackCount, available(a));
  } else {
    // An indefinite free space: the largest of what each item crossing a flexible track and each flexible track needs.
    for (GridSizingItem& si : items) {
      if (!si.spansFlex) continue;
      const LayoutUnit maxContent = si.owner->contribution(si, Contribution::MaxContentMaximums, constraint, st);
      frSize = std::max(frSize, findFrSize(si.span.start, si.span.end, maxContent));
    }
    for (const GridTrack& t : st.tracks) {
      if (t.hasFlexMax()) frSize = std::max(frSize, t.baseSize.rawValue() / std::max(static_cast<double>(t.flexFactor), 1.0));
    }
    // If that makes the grid smaller than its min size or larger than its max size, the step is redone with that size.
    double total = static_cast<double>(st.gutter.rawValue()) * std::max(nonCollapsedTrackCount(st) - 1, 0);
    for (const GridTrack& t : st.tracks) {
      if (t.isCollapsed) continue;
      total += t.hasFlexMax() ? std::max<double>(t.baseSize.rawValue(), frSize * t.flexFactor) : t.baseSize.rawValue();
    }
    const LayoutUnit minSize = minAvailable(a), maxSize = maxAvailable(a);
    if (minSize != kIndefiniteSize && minSize > LayoutUnit() && total < minSize.rawValue()) frSize = findFrSize(0, st.trackCount, minSize);
    else if (maxSize != kIndefiniteSize && maxSize != LayoutUnit::max() && total > maxSize.rawValue()) frSize = findFrSize(0, st.trackCount, maxSize);
  }
  // Products of the fr size and a flex factor lose their fraction in a LayoutUnit: what is lost goes on to the next track, so
  // that the whole free space gets distributed. The epsilon rounds up what is very close to the next integer.
  double leftover = 0;
  for (GridTrack& t : st.tracks) {
    if (!t.hasFlexMax() || t.isCollapsed) continue;
    const double share = frSize * t.flexFactor + leftover;
    if (!(share + std::numeric_limits<double>::epsilon() < static_cast<double>(LayoutUnit::kRawMax))) continue;
    const LayoutUnit expanded = LayoutUnit::fromRawValue(static_cast<int32_t>(share + std::numeric_limits<double>::epsilon()));
    if (expanded >= t.baseSize) {
      t.increaseBaseSize(expanded);
      if (t.growthLimit < expanded) t.growthLimit = expanded;
      leftover = std::fmod(std::max(share - expanded.rawValue(), 0.0), 1.0);
    }
  }
}

// §12.8.
void GridNode::stretchAutoTracks(GridAxis a, GridSizingConstraint constraint) {
  LayoutUnit freeSpace = determineFreeSpace(a, constraint);
  GridAxisState& st = axis(a);
  // An indefinite free space under a min size of the grid: what is missing to that.
  if (freeSpace == kIndefiniteSize) {
    if (constraint != GridSizingConstraint::Layout && a == GridAxis::Columns) return;
    const LayoutUnit minSize = minAvailable(a);
    if (minSize == kIndefiniteSize) return;
    freeSpace = (minSize - totalTrackSize(st)).clampNegativeToZero();
  }
  if (freeSpace == LayoutUnit()) return;
  const style::ContentAlignment& alignment = a == GridAxis::Columns ? style().justifyContent() : style().alignContent();
  if (alignment.distribution != style::ContentDistribution::Stretch &&
      !(alignment.distribution == style::ContentDistribution::Default && alignment.position == style::ContentPosition::Normal)) {
    return;
  }
  std::vector<GridTrackShare> grow;
  for (GridTrack& t : st.tracks) {
    if (t.hasAutoMax() && !t.isFitContent && !t.isCollapsed) grow.push_back({&t, 1.0, true});
  }
  if (grow.empty()) return;
  distributeExtraSpace(freeSpace, Contribution::FreeSpace, grow);
  for (const GridTrackShare& s : grow) {
    GridTrack* t = s.track;
    t->baseSize += t->itemIncurredIncrease;
    if (t->growthLimit < t->baseSize) t->growthLimit = t->baseSize;
  }
}

}  // namespace web::layout
