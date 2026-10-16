// Block fragmentation helpers (CSS Fragmentation 3). Created by w0-layout; replaced by
// layout-multicol-fragmentation.
#include "layout/fragmentation/fragmentation_utils.h"

namespace web::layout {

bool involvedInBlockFragmentation(const ConstraintSpace& s) { return s.fragmentationType() != FragmentationType::None; }

LayoutUnit fragmentainerSpaceLeft(const ConstraintSpace& space, LayoutUnit blockOffset) {
  if (!involvedInBlockFragmentation(space) || space.fragmentainerBlockSize() < LayoutUnit()) return LayoutUnit::max();
  return (space.fragmentainerBlockSize() - space.fragmentainerOffset() - blockOffset).clampNegativeToZero();
}

}  // namespace web::layout
