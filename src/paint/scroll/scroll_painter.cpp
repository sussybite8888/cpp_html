// ScrollPainter (docs/design/paint.md §4 Scrollbars). Scrollbars are never painted headless (--hide-scrollbars,
// ARCHITECTURE.md §15). Interactive mode paints macOS overlay scrollbars in the Overlay phase: a thumb over the content, no
// track and no space taken from it, honouring scrollbar-color and scrollbar-width (CSS Scrollbars 1). Scroll clips and offsets
// themselves are ClipNodes/ScrollNodes built in property_trees.cpp.
#include <algorithm>

#include "dom/document.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/compositing.h"
#include "paint/painters.h"
#include "paint/property_trees.h"
#include "style/computed_style.h"

namespace web::paint {

namespace {

constexpr float kThumbWidth = 7, kThinThumbWidth = 5, kEdgeInset = 2, kMinThumbLength = 18;

// The thumb's length along a track of `track` px: the visible share of the content (at least kMinThumbLength).
float thumbLength(float track, float visible, float content) { return std::clamp(track * visible / content, std::min(kMinThumbLength, track), track); }

// One thumb along `length` of the scrollport: its size is the visible share of the content, its place the scrolled share.
void paintThumb(DisplayListBuilder& builder, gfx::Rect port, bool vertical, float visible, float content, float offset, float minOffset, float width,
                gfx::Color color) {
  if (!(content > visible + 0.5f) || !(visible > 0)) return;
  float track = (vertical ? port.height : port.width) - 2 * kEdgeInset;
  if (track <= 0) return;
  float length = thumbLength(track, visible, content);
  float position = (offset - minOffset) / (content - visible) * (track - length);
  position = std::clamp(position, 0.0f, track - length);
  gfx::RoundedRect thumb;
  if (vertical) thumb.rect = gfx::Rect(port.right() - kEdgeInset - width, port.y + kEdgeInset + position, width, length);
  else thumb.rect = gfx::Rect(port.x + kEdgeInset + position, port.bottom() - kEdgeInset - width, length, width);
  gfx::Size radius(width / 2, width / 2);
  thumb.topLeft = thumb.topRight = thumb.bottomRight = thumb.bottomLeft = radius;
  builder.fillRoundedRect(thumb, gfx::Paint::solid(color));
}

}  // namespace

void ScrollPainter::paintOverlay(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const layout::LayoutObject* object = f.layoutObject();
  if (!object || !object->isBox() || ctx.options().scrollbarOpacity <= 0) return;
  const auto& box = static_cast<const layout::LayoutBox&>(*object);
  const layout::ScrollableArea* area = box.scrollableArea();
  if (!area) return;
  // The viewport's scrollbars paint from the root element's scrollbar properties and in viewport space; CSS Overflow 3 §3.3:
  // its overflow is the root's, or <body>'s when the root's is visible.
  const bool viewport = box.isView();
  dom::Document& document = ctx.view().document();
  const layout::LayoutObject* rootObject = viewport && document.documentElement() ? document.documentElement()->layoutObject() : nullptr;
  const style::ComputedStyle& s = rootObject ? rootObject->style() : box.style();
  const layout::LayoutObject* bodyObject = rootObject && document.body() ? document.body()->layoutObject() : nullptr;
  const bool rootVisible = s.overflowX() == style::EOverflow::Visible && s.overflowY() == style::EOverflow::Visible;
  const style::ComputedStyle& overflowStyle = rootVisible && bodyObject ? bodyObject->style() : s;
  if (s.scrollbarWidth() == style::EScrollbarWidth::None) return;
  const float width = s.scrollbarWidth() == style::EScrollbarWidth::Thin ? kThinThumbWidth : kThumbWidth;
  // Without scrollbar-color the thumb is macOS's translucent black on a light page.
  gfx::Color color = gfx::Color::fromRGBA8(0, 0, 0, 128);
  const style::ScrollbarColor& scrollbarColor = s.scrollbarColor();
  if (!scrollbarColor.isAuto) color = scrollbarColor.thumb.resolve(s.color().resolve(gfx::Color::black()));
  color = color.multipliedAlpha(ctx.options().scrollbarOpacity);

  gfx::Point scroll = area->scrollOffset(), minimum = area->minimumScrollOffset();
  layout::PhysicalRect overflow = area->scrollableOverflowRect();
  layout::PhysicalSize visible = area->visibleSize();
  gfx::Rect port;
  if (viewport) {
    port = gfx::Rect(0, 0, ctx.view().viewportSize().width.toFloat(), ctx.view().viewportSize().height.toFloat());
    ctx.setState(PropertyTreeState{});
  } else {
    const BoxPaintProperties* props = ctx.trees().propertiesFor(box);
    if (props) ctx.setState(props->local);
    layout::PhysicalRect padding = f.paddingBoxRect();
    port = gfx::Rect(offset.left.toFloat() + padding.x().toFloat(), offset.top.toFloat() + padding.y().toFloat(), padding.width().toFloat(), padding.height().toFloat());
  }
  // CSS Overflow 3 §3: hidden is scrollable by script but shows no scrollbar; the viewport's visible means auto.
  auto shows = [&](style::EOverflow v) { return v == style::EOverflow::Scroll || v == style::EOverflow::Auto || (viewport && v == style::EOverflow::Visible); };
  if (shows(overflowStyle.overflowY()))
    paintThumb(ctx.builder(), port, true, visible.height.toFloat(), overflow.height().toFloat(), scroll.y, minimum.y, width, color);
  if (shows(overflowStyle.overflowX()))
    paintThumb(ctx.builder(), port, false, visible.width.toFloat(), overflow.width().toFloat(), scroll.x, minimum.x, width, color);
}

// What the compositor needs to move the viewport's vertical thumb along its track (compositing.h): the same geometry as
// paintThumb, for the viewport's scrollport.
std::optional<ViewportThumb> viewportThumb(const layout::LayoutView& view) {
  const layout::ScrollableArea* area = view.scrollableArea();
  if (!area) return std::nullopt;
  const float visible = area->visibleSize().height.toFloat(), content = area->scrollableOverflowRect().height().toFloat();
  const float track = view.viewportSize().height.toFloat() - 2 * kEdgeInset;
  if (!(content > visible + 0.5f) || !(visible > 0) || track <= 0) return std::nullopt;
  ViewportThumb t;
  t.trackLength = track;
  t.thumbLength = thumbLength(track, visible, content);
  t.visible = visible;
  t.content = content;
  t.minOffset = area->minimumScrollOffset().y;
  t.offset = area->scrollOffset().y;
  return t;
}

}  // namespace web::paint
