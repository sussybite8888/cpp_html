// Float exclusion space (CSS 2.1 §9.5). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/exclusions/exclusion_space.h"

namespace web::layout {

bool LayoutOpportunity::isBlockDeltaBelowShapes(LayoutUnit blockDelta) const {
  // Without shape-outside every band is rectangular, so any delta is below the shapes.
  return shapeLineLeft.empty() || blockDelta >= LayoutUnit();
}

const std::vector<ExclusionArea>& ExclusionSpace::areas() const {
  static const std::vector<ExclusionArea> kEmpty;
  return areas_ ? *areas_ : kEmpty;
}

void ExclusionSpace::add(const ExclusionArea& area) {
  if (!areas_) areas_ = std::make_shared<std::vector<ExclusionArea>>();
  else if (areas_.use_count() > 1) areas_ = std::make_shared<std::vector<ExclusionArea>>(*areas_);  // copy on write
  areas_->push_back(area);
}

bool ExclusionSpace::operator==(const ExclusionSpace& o) const {
  if (areas_ == o.areas_) return true;
  return areas() == o.areas();
}

// CSS 2.1 §9.5.1 layout opportunities. Wave 0 places floats without exclusions (layout.md §15), so the whole
// available inline size from `offset` down is one opportunity; layout-block-sizing implements the band search.
std::vector<LayoutOpportunity> ExclusionSpace::allLayoutOpportunities(BfcOffset offset, LayoutUnit available) const {
  LayoutOpportunity o;
  o.start = offset;
  o.inlineSize = available.clampNegativeToZero();
  return {o};
}
LayoutOpportunity ExclusionSpace::findLayoutOpportunity(BfcOffset offset, LayoutUnit available, LayoutUnit) const {
  return allLayoutOpportunities(offset, available).front();
}

LayoutUnit ExclusionSpace::clearanceOffset(style::EClear clear) const {
  LayoutUnit result = LayoutUnit::min();
  if (clear == style::EClear::None) return result;
  const bool left = clear != style::EClear::Right && clear != style::EClear::InlineEnd;
  const bool right = clear != style::EClear::Left && clear != style::EClear::InlineStart;
  for (const ExclusionArea& a : areas()) {
    const bool isRight = a.type == style::EFloat::Right;
    if ((isRight && right) || (!isRight && left)) result = gfx::layoutMax(result, a.rect.end.blockOffset);
  }
  return result;
}

LayoutUnit ExclusionSpace::lastFloatBlockStart() const {
  LayoutUnit result = LayoutUnit::min();
  for (const ExclusionArea& a : areas()) result = gfx::layoutMax(result, a.rect.start.blockOffset);
  return result;
}

}  // namespace web::layout
