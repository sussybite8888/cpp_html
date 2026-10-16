// Block fragmentation helpers (CSS Fragmentation 3 §3-§4, docs/design/layout.md §11). Created by w0-layout;
// owned afterwards by layout-multicol-fragmentation.
#pragma once

#include "layout/constraint_space.h"

namespace web::layout {

// Whether layout under `space` takes part in block fragmentation.
bool involvedInBlockFragmentation(const ConstraintSpace&);
// Block space left in the current fragmentainer at `blockOffset` (LayoutUnit::max() when not fragmented).
LayoutUnit fragmentainerSpaceLeft(const ConstraintSpace&, LayoutUnit blockOffset);

}  // namespace web::layout
