// Per-box scroll state of scroll containers and the viewport (docs/design/layout.md §12, CSS Overflow 3 §3,
// CSSOM View §6). Scroll offsets are applied by paint and geometry queries, never by layout. Headless scrollbars
// have zero thickness (ARCHITECTURE.md §15). Created by w0-layout; owned afterwards by layout-cssom-view-json (snap data
// by browser-scrolling).
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "gfx/geometry.h"
#include "layout/geometry/physical.h"
#include "layout/layout_types.h"
#include "style/types/scroll.h"

namespace web::layout {

class LayoutBox;

// CSS Scroll Snap 1 values: the computed types of style (their shapes are identical by design).
using ScrollSnapAlign = style::ScrollSnapAlign;
using ScrollSnapType = style::ScrollSnapType;
struct SnapAreaData {
  PhysicalRect rect;
  ScrollSnapAlign align;
  bool mustSnap = false;
};
struct SnapContainerData {
  ScrollSnapType type;
  PhysicalRect snapport;
  std::vector<SnapAreaData> areas;
  PhysicalBoxStrut scrollPadding;
};

class ScrollableArea {
 public:
  explicit ScrollableArea(LayoutBox&);
  LayoutBox& box() const { return box_; }
  gfx::Point scrollOffset() const { return offset_; }
  void setScrollOffset(gfx::Point, ScrollType);  // clamps; marks the box for paint
  gfx::Point minimumScrollOffset() const;        // RTL / flipped blocks: negative
  gfx::Point maximumScrollOffset() const;
  // Scrollable overflow relative to the padding box origin (CSS Overflow 3 §2.2), including the padding box.
  PhysicalRect scrollableOverflowRect() const;
  PhysicalSize visibleSize() const;  // the scrollport (padding box minus scrollbars)
  bool hasHorizontalScrollbar() const { return false; }
  bool hasVerticalScrollbar() const { return false; }
  LayoutUnit scrollbarThickness() const { return LayoutUnit(); }
  const SnapContainerData* snapData() const { return snapData_.get(); }
  void setSnapData(std::unique_ptr<SnapContainerData> d) { snapData_ = std::move(d); }

 private:
  LayoutBox& box_;
  gfx::Point offset_;
  std::unique_ptr<SnapContainerData> snapData_;
};

}  // namespace web::layout
