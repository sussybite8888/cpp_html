// ScrollableArea (docs/design/layout.md §12). Created by w0-layout; owned afterwards by layout-cssom-view-json.
#include "layout/scroll/scrollable_area.h"

#include <algorithm>
#include <cmath>

#include "layout/fragment/physical_fragment.h"
#include "layout/layout_view.h"

namespace web::layout {

ScrollableArea::ScrollableArea(LayoutBox& box) : box_(box) {}

PhysicalSize ScrollableArea::visibleSize() const {
  if (box_.isView()) return {static_cast<LayoutView&>(box_).viewportSize().width,
                             static_cast<LayoutView&>(box_).viewportSize().height};
  const PhysicalBoxFragment* f = box_.firstFragment();
  return f ? f->paddingBoxRect().size : PhysicalSize();
}

PhysicalRect ScrollableArea::scrollableOverflowRect() const {
  if (box_.isView()) return static_cast<LayoutView&>(box_).documentRectPhysical();
  const PhysicalBoxFragment* f = box_.firstFragment();
  if (!f) return {};
  PhysicalRect padding = f->paddingBoxRect();
  PhysicalRect overflow = f->scrollableOverflow();
  overflow.uniteEvenIfEmpty(padding);
  return overflow.moved(-padding.offset);
}

// CSSOM View §6: the scroll origin is the padding box's top-left (block-start/inline-start for other flows), so
// overflow before it yields negative minimum offsets: an RTL scroller, vertical-rl and the reversed flex directions
// start at offset 0 on their start side and reach negative offsets towards the overflow. The scrollable overflow rect
// holds the reachable overflow only (layout drops the unreachable side, CSS Overflow 3 §2.2). Blink's contents and
// visible sizes are whole pixels, hence the rounding.
gfx::Point ScrollableArea::minimumScrollOffset() const {
  PhysicalRect o = scrollableOverflowRect();
  return {std::min(0.f, std::round(o.x().toFloat())), std::min(0.f, std::round(o.y().toFloat()))};
}

gfx::Point ScrollableArea::maximumScrollOffset() const {
  PhysicalRect o = scrollableOverflowRect();
  PhysicalSize v = visibleSize();
  return {std::max(0.f, std::round((o.right() - v.width).toFloat())),
          std::max(0.f, std::round((o.bottom() - v.height).toFloat()))};
}

// CSSOM View §6.4: a programmatic scroll lands on a whole physical pixel (Blink snaps the requested offset to the pixel grid
// before clamping, so scrollTop = 10.5 reads back 11), and never outside [minimum, maximum].
void ScrollableArea::setScrollOffset(gfx::Point p, ScrollType) {
  if (!std::isfinite(p.x)) p.x = 0;
  if (!std::isfinite(p.y)) p.y = 0;
  gfx::Point lo = minimumScrollOffset(), hi = maximumScrollOffset();
  gfx::Point clamped{std::clamp(std::round(p.x), lo.x, hi.x), std::clamp(std::round(p.y), lo.y, hi.y)};
  if (clamped == offset_) return;
  offset_ = clamped;
  box_.setNeedsPaint();
}

}  // namespace web::layout
