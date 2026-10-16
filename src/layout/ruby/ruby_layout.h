// Ruby layout declarations (CSS Ruby 1 §4, docs/design/layout.md §11). The entry points are in layout_algorithm.h.
// Declared by w0-layout; owned by layout-ruby.
#pragma once

#include <vector>

#include "layout/geometry/logical.h"

namespace web::layout {

// A ruby column (base + annotations) as the line breaker carries it in InlineItemResult::rubyColumn.
struct RubyColumn {
  uint32_t startItemIndex = 0, endItemIndex = 0;  // base items in the containing InlineItemsData
  std::vector<LayoutUnit> annotationInlineSizes;  // one per annotation level
  LayoutUnit baseInlineSize;
  bool annotationsOver = true;                    // ruby-position
};

}  // namespace web::layout
