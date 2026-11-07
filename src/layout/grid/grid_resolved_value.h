// CSS Grid 2 §7.2.6 the resolved value of grid-template-columns and grid-template-rows: for a laid out grid container, its used
// track sizes with their line names. For layout's style::ResolvedValueProvider (layout-cssom-view-json). Owned by layout-grid.
#pragma once

#include <optional>

#include "base/string.h"

namespace web::layout {

class LayoutBox;

// Nothing when the box is not a grid container with a layout, or has no tracks in that axis: the computed value it is then.
std::optional<String> resolvedGridTrackList(const LayoutBox&, bool columns);

}  // namespace web::layout
