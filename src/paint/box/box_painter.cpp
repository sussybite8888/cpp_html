// BoxPainter and InlineBoxPainter (docs/design/paint.md §4). Wave 0 (w0-paint) paints solid background colors and
// borders (every present style drawn solid); paint-box-decorations owns this directory and implements background
// images and layers, every border style, radii, border-image, box-shadow, outlines and column rules.
#include "paint/painters.h"

#include "dom/document.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"

namespace web::paint {

namespace {

css::Keyword borderStyleKeyword(style::EBorderStyle s) {
  switch (s) {
    case style::EBorderStyle::None: return css::Keyword::None;
    case style::EBorderStyle::Hidden: return css::Keyword::Hidden;
    case style::EBorderStyle::Dotted: return css::Keyword::Dotted;
    case style::EBorderStyle::Dashed: return css::Keyword::Dashed;
    case style::EBorderStyle::Solid: return css::Keyword::Solid;
    case style::EBorderStyle::Double: return css::Keyword::Double;
    case style::EBorderStyle::Groove: return css::Keyword::Groove;
    case style::EBorderStyle::Ridge: return css::Keyword::Ridge;
    case style::EBorderStyle::Inset: return css::Keyword::Inset;
    case style::EBorderStyle::Outset: return css::Keyword::Outset;
  }
  return css::Keyword::None;
}

// CSS Backgrounds 3 §2.11.2: the root element's background is the canvas background (painted by paintDocument),
// and so is <body>'s when it was propagated.
bool backgroundPropagatedToCanvas(const layout::LayoutObject& o, const PaintContext& ctx) {
  if (&o == ctx.canvasBackgroundSource()) return true;
  return o.node() && o.node() == ctx.view().document().documentElement();
}

// Background color and borders of one fragment. The border box is snapped to whole CSS px as Chrome snaps box
// edges (avoids anti-aliased seams between adjacent boxes).
void paintDecorations(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  if (!o) return;
  const style::ComputedStyle& s = f.style();
  if (s.visibility() != style::EVisibility::Visible) return;
  gfx::IntRect snapped = gfx::pixelSnappedIntRect(gfx::LayoutRect(offset.left, offset.top, f.size().width, f.size().height));
  gfx::Rect box = snapped.to<float>();
  if (box.isEmpty() || !box.intersects(ctx.cullRectInLocalSpace())) return;
  gfx::Color current = s.color().resolve(gfx::Color::black());
  if (!backgroundPropagatedToCanvas(*o, ctx)) {
    gfx::Color bg = s.backgroundColor().resolve(current);
    if (!bg.isTransparent()) ctx.builder().fillRect(box, gfx::Paint::solid(bg));
  }
  const layout::PhysicalBoxStrut& w = f.borders();
  DrawBorderItem border;
  border.edges[0] = BorderEdge{s.borderTopColor().resolve(current), borderStyleKeyword(s.borderTopStyle()), w.top.toFloat()};
  border.edges[1] = BorderEdge{s.borderRightColor().resolve(current), borderStyleKeyword(s.borderRightStyle()), w.right.toFloat()};
  border.edges[2] = BorderEdge{s.borderBottomColor().resolve(current), borderStyleKeyword(s.borderBottomStyle()), w.bottom.toFloat()};
  border.edges[3] = BorderEdge{s.borderLeftColor().resolve(current), borderStyleKeyword(s.borderLeftStyle()), w.left.toFloat()};
  bool any = false;
  for (const BorderEdge& e : border.edges) any = any || (e.isPresent() && !e.color.isTransparent());
  if (!any) return;
  border.outer.rect = box;
  border.inner.rect = gfx::Rect::fromEdges(box.x + border.edges[3].width, box.y + border.edges[0].width,
                                           box.right() - border.edges[1].width, box.bottom() - border.edges[2].width);
  if (border.inner.rect.width < 0) border.inner.rect.width = 0;
  if (border.inner.rect.height < 0) border.inner.rect.height = 0;
  ctx.builder().drawBorder(std::move(border));
}

}  // namespace

void BoxPainter::paint(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintPhase phase,
                       PaintContext& ctx) {
  if (phase == PaintPhase::BlockBackground) paintDecorations(f, offset, ctx);
}

void InlineBoxPainter::paint(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintPhase phase,
                             PaintContext& ctx) {
  if (phase == PaintPhase::Foreground) paintDecorations(f, offset, ctx);
}

}  // namespace web::paint
