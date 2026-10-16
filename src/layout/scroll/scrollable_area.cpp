// ScrollableArea (docs/design/layout.md §12). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/scroll/scrollable_area.h"

#include <algorithm>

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
// overflow before it yields negative minimum offsets.
gfx::Point ScrollableArea::minimumScrollOffset() const {
  PhysicalRect o = scrollableOverflowRect();
  return {std::min(0.f, o.x().toFloat()), std::min(0.f, o.y().toFloat())};
}

gfx::Point ScrollableArea::maximumScrollOffset() const {
  PhysicalRect o = scrollableOverflowRect();
  PhysicalSize v = visibleSize();
  return {std::max(0.f, (o.right() - v.width).toFloat()), std::max(0.f, (o.bottom() - v.height).toFloat())};
}

void ScrollableArea::setScrollOffset(gfx::Point p, ScrollType) {
  gfx::Point lo = minimumScrollOffset(), hi = maximumScrollOffset();
  gfx::Point clamped{std::clamp(p.x, lo.x, hi.x), std::clamp(p.y, lo.y, hi.y)};
  if (clamped == offset_) return;
  offset_ = clamped;
  box_.setNeedsPaint();
}

}  // namespace web::layout
