// Float exclusion space (CSS 2.1 §9.5, Blink's ExclusionSpace). Created by w0-layout; owned afterwards by
// layout-block-sizing.
#include "layout/exclusions/exclusion_space.h"

#include <algorithm>

namespace web::layout {

const std::vector<ExclusionArea>& ExclusionSpace::areas() const {
  static const std::vector<ExclusionArea> kEmpty;
  return data_ ? data_->areas : kEmpty;
}

ExclusionSpace::Data& ExclusionSpace::mutableData() {
  if (!data_) {
    data_ = std::make_shared<Data>();
    data_->bands.push_back({LayoutUnit::min()});
  } else if (data_.use_count() > 1) {
    data_ = std::make_shared<Data>(*data_);  // copy on write
  }
  return *data_;
}

// The index of the band starting at `blockOffset`, made if there was none.
size_t ExclusionSpace::splitBandAt(Data& d, LayoutUnit blockOffset) {
  auto it = std::upper_bound(d.bands.begin(), d.bands.end(), blockOffset,
                             [](LayoutUnit v, const Band& b) { return v < b.blockStart; });
  const size_t before = static_cast<size_t>(it - d.bands.begin()) - 1;
  if (d.bands[before].blockStart == blockOffset) return before;
  Band band = d.bands[before];
  band.blockStart = blockOffset;
  d.bands.insert(it, band);
  return before + 1;
}

void ExclusionSpace::add(const ExclusionArea& area) {
  Data& d = mutableData();
  d.areas.push_back(area);
  d.lastFloatBlockStart = gfx::layoutMax(d.lastFloatBlockStart, area.rect.start.blockOffset);
  const bool isLeft = area.type != style::EFloat::Right;
  LayoutUnit& clearance = isLeft ? d.leftClearance : d.rightClearance;
  clearance = gfx::layoutMax(clearance, area.rect.end.blockOffset);
  if (area.shape) {
    d.hasShapes = true;
    d.shapesBlockEnd = gfx::layoutMax(d.shapesBlockEnd, area.rect.end.blockOffset);
  }
  // A float without inline or block size affects where later floats go and clearance, not the free space.
  if (area.rect.end.lineOffset <= area.rect.start.lineOffset ||
      area.rect.end.blockOffset <= area.rect.start.blockOffset) {
    return;
  }
  const size_t first = splitBandAt(d, area.rect.start.blockOffset);
  const size_t end = splitBandAt(d, area.rect.end.blockOffset);
  for (size_t i = first; i < end; ++i) {
    Band& band = d.bands[i];
    if (isLeft) band.left = gfx::layoutMax(band.left, area.rect.end.lineOffset);
    else band.right = gfx::layoutMin(band.right, area.rect.start.lineOffset);
  }
}

void ExclusionSpace::addInitialLetterClearance(LayoutUnit blockEnd) {
  Data& d = mutableData();
  d.initialLetterClearance = gfx::layoutMax(d.initialLetterClearance, blockEnd);
}

void ExclusionSpace::clearInitialLetterClearance() {
  if (data_ && data_->initialLetterClearance != LayoutUnit::min()) mutableData().initialLetterClearance = LayoutUnit::min();
}

bool ExclusionSpace::operator==(const ExclusionSpace& o) const {
  if (data_ == o.data_) return true;
  return areas() == o.areas() && initialLetterClearance() == o.initialLetterClearance();
}

// CSS 2.1 §9.5.1. A rectangle starts where the free range widens (or at the query) and goes down until the free range
// no longer holds it: then it is closed off, and the part of it that still fits goes on, as long as it could not have
// started higher.
void ExclusionSpace::forEachLayoutOpportunity(BfcOffset offset, LayoutUnit available,
                                              const std::function<bool(const LayoutOpportunity&)>& visit) const {
  const LayoutUnit queryLeft = offset.lineOffset;
  const LayoutUnit queryRight = queryLeft + available.clampNegativeToZero();
  if (!data_) {
    visit({offset, queryRight - queryLeft});
    return;
  }
  const std::vector<Band>& bands = data_->bands;
  const size_t first = static_cast<size_t>(std::upper_bound(bands.begin(), bands.end(), offset.blockOffset,
                                                            [](LayoutUnit v, const Band& b) { return v < b.blockStart; }) -
                                           bands.begin()) - 1;
  struct Clipped {
    LayoutUnit left, right;
    bool usable;
  };
  const auto clip = [&](const Band& b) {
    return Clipped{gfx::layoutMax(b.left, queryLeft), gfx::layoutMin(b.right, queryRight),
                   b.left <= queryRight && b.right >= queryLeft && b.left <= b.right};
  };
  const LayoutUnit shapesEnd = data_->shapesBlockEnd;
  for (size_t start = first; start < bands.size(); ++start) {
    const Clipped top = clip(bands[start]);
    if (!top.usable) continue;
    const bool hasAbove = start > first;
    const Clipped above = hasAbove ? clip(bands[start - 1]) : Clipped{};
    const auto startsHigher = [&](LayoutUnit left, LayoutUnit right) {
      return hasAbove && above.usable && left >= above.left && right <= above.right;
    };
    if (startsHigher(top.left, top.right)) continue;
    const LayoutUnit blockStart = start == first ? offset.blockOffset : bands[start].blockStart;
    LayoutUnit left = top.left, right = top.right;
    for (size_t next = start + 1;; ++next) {
      if (next == bands.size()) {
        if (visit({{left, blockStart}, right - left, LayoutUnit::max(), shapesEnd})) return;
        break;
      }
      const Clipped band = clip(bands[next]);
      if (band.usable && band.left <= left && band.right >= right) continue;
      if (visit({{left, blockStart}, right - left, bands[next].blockStart, shapesEnd})) return;
      if (!band.usable) break;
      left = gfx::layoutMax(left, band.left);
      right = gfx::layoutMin(right, band.right);
      if (left > right || startsHigher(left, right)) break;
    }
  }
}

std::vector<LayoutOpportunity> ExclusionSpace::allLayoutOpportunities(BfcOffset offset, LayoutUnit available) const {
  std::vector<LayoutOpportunity> result;
  forEachLayoutOpportunity(offset, available, [&](const LayoutOpportunity& o) {
    result.push_back(o);
    return false;
  });
  return result;
}

LayoutOpportunity ExclusionSpace::findLayoutOpportunity(BfcOffset offset, LayoutUnit available, LayoutUnit minimumInline,
                                                        LayoutUnit minimumBlock) const {
  LayoutOpportunity found;
  forEachLayoutOpportunity(offset, available, [&](const LayoutOpportunity& o) {
    found = o;
    return o.inlineSize >= minimumInline && (o.isBlockSizeIndefinite() || o.blockSize() >= minimumBlock);
  });
  return found;
}

LayoutOpportunity ExclusionSpace::lastLayoutOpportunity(BfcOffset offset, LayoutUnit available) const {
  LayoutOpportunity last;
  last.start = offset;
  last.inlineSize = available.clampNegativeToZero();
  if (!data_) return last;
  const Band& band = data_->bands.back();
  last.start.blockOffset = gfx::layoutMax(offset.blockOffset, band.blockStart);
  last.shapesBlockEnd = data_->shapesBlockEnd;
  return last;
}

LayoutUnit ExclusionSpace::clearanceOffset(style::EClear clear) const {
  if (!data_ || clear == style::EClear::None) return LayoutUnit::min();
  const bool left = clear != style::EClear::Right && clear != style::EClear::InlineEnd;
  const bool right = clear != style::EClear::Left && clear != style::EClear::InlineStart;
  LayoutUnit result = LayoutUnit::min();
  if (left) result = gfx::layoutMax(result, data_->leftClearance);
  if (right) result = gfx::layoutMax(result, data_->rightClearance);
  return result;
}

LayoutUnit ExclusionSpace::lastFloatBlockStart() const { return data_ ? data_->lastFloatBlockStart : LayoutUnit::min(); }

// CSS Shapes 1 §2: a line next to a float with shape-outside wraps around the shape instead of the margin box. Every
// float beside the line has its say, as a margin box or as what its shape has in the line's range (Blink's
// LayoutOpportunity::ComputeLineLeftOffset and ComputeLineRightOffset), and the line never goes beyond the rectangle
// of its opportunity on the side it would widen by leaving the shape.
std::pair<LayoutUnit, LayoutUnit> ExclusionSpace::lineEdgesWithShapes(const LayoutOpportunity& rect,
                                                                      LayoutUnit containerLeft, LayoutUnit containerRight,
                                                                      LayoutUnit blockStart, LayoutUnit blockEnd) const {
  LayoutUnit left = containerLeft, right = containerRight;
  for (const ExclusionArea& area : areas()) {
    const bool overlaps = blockEnd > blockStart ? area.rect.start.blockOffset < blockEnd && area.rect.end.blockOffset > blockStart
                                                : area.rect.start.blockOffset <= blockStart && area.rect.end.blockOffset > blockStart;
    if (!overlaps) continue;
    const bool isLeft = area.type != style::EFloat::Right;
    if (area.shape) {
      const auto [shapeLeft, shapeRight] =
          area.shape->lineEdges(blockStart - area.shapeBlockDelta, blockEnd - area.shapeBlockDelta);
      if (shapeRight < shapeLeft) continue;
      if (isLeft) left = gfx::layoutMax(left, gfx::layoutMin(shapeRight, area.rect.end.lineOffset));
      else right = gfx::layoutMin(right, gfx::layoutMax(shapeLeft, area.rect.start.lineOffset));
    } else if (isLeft) {
      left = gfx::layoutMax(left, area.rect.end.lineOffset);
    } else {
      right = gfx::layoutMin(right, area.rect.start.lineOffset);
    }
  }
  left = gfx::layoutMin(left, rect.lineEndOffset());
  right = gfx::layoutMax(right, rect.start.lineOffset);
  return {left, right};
}

ExclusionSpace ExclusionSpace::movedBy(LayoutUnit delta) const {
  ExclusionSpace moved;
  if (initialLetterClearance() != LayoutUnit::min()) moved.addInitialLetterClearance(initialLetterClearance() + delta);
  for (const ExclusionArea& area : areas()) {
    ExclusionArea a = area;
    a.rect.start.blockOffset += delta;
    a.rect.end.blockOffset += delta;
    a.shapeBlockDelta += delta;
    moved.add(a);
  }
  return moved;
}

}  // namespace web::layout
