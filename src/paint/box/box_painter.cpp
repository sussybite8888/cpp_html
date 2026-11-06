// BoxPainter and InlineBoxPainter (docs/design/paint.md §4). The box's decorations are painted in CSS Backgrounds 3
// order (§7.1, "Painting order"): outer box-shadows, background color and images, inset box-shadows, then the border
// (border-image or border-style per side). Outlines, collapsed table borders and the focus ring paint after the
// content (phases Outline and SelfOutline); column rules with the box's own decorations. mask-border is not painted
// here: it is a mask of the box's effect layer (renderMaskBorder in border_image.h supplies its raster).
#include "paint/painters.h"

#include <algorithm>

#include "dom/document.h"
#include "layout/fragment/fragment_data.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/box/background_painter.h"
#include "paint/box/border_image.h"
#include "paint/box/border_painter.h"
#include "paint/box/box_geometry.h"
#include "paint/box/outline_painter.h"
#include "paint/box/shadow_painter.h"
#include "paint/box/table_column_painter.h"
#include "style/computed_style.h"

namespace web::paint {

namespace {

using namespace box;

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

// CSS Backgrounds 3 §2.11.2: the root element's background is the canvas background (its color is painted by
// paintDocument, its images here across the whole canvas), and so is <body>'s when it was propagated.
bool backgroundPropagatedToCanvas(const layout::LayoutObject& o, const PaintContext& ctx) {
  if (&o == ctx.canvasBackgroundSource()) return true;
  return o.node() && o.node() == ctx.view().document().documentElement();
}

bool isTableInternal(style::EDisplay d) {
  using D = style::EDisplay;
  return d == D::TableCell || d == D::TableRow || d == D::TableRowGroup || d == D::TableHeaderGroup || d == D::TableFooterGroup ||
         d == D::TableColumn || d == D::TableColumnGroup;
}

// CSS Tables 3 §7.1: with border-collapse: collapse the table's grid draws every border (TableFragmentData), so the
// table, its rows, row groups and cells paint none of their own.
bool bordersDrawnByTableGrid(const layout::PhysicalBoxFragment& f, const style::ComputedStyle& s) {
  if (s.borderCollapse() != style::EBorderCollapse::Collapse) return false;
  if (isTableInternal(s.display())) return true;
  if (s.display() == style::EDisplay::Table || s.display() == style::EDisplay::InlineTable) {
    const auto* data = dynamic_cast<const layout::TableFragmentData*>(f.extensionData());
    return data && data->hasCollapsedBorders;
  }
  return false;
}

void paintBorders(PaintContext& ctx, const layout::PhysicalBoxFragment& f, const style::ComputedStyle& s, const BoxGeometry& g,
                  gfx::Color currentColor) {
  if (bordersDrawnByTableGrid(f, s)) return;
  if (g.border.isZero()) return;
  if (paintBorderImage(ctx, s, g)) return;   // CSS Backgrounds 3 §6: a loaded border-image replaces the border-style
  BorderRing ring;
  ring.outer = g.outer;
  ring.inner = g.paddingBox;
  ring.edges[0] = BorderEdge{s.borderTopColor().resolve(currentColor), borderStyleKeyword(s.borderTopStyle()), g.border.top};
  ring.edges[1] = BorderEdge{s.borderRightColor().resolve(currentColor), borderStyleKeyword(s.borderRightStyle()), g.border.right};
  ring.edges[2] = BorderEdge{s.borderBottomColor().resolve(currentColor), borderStyleKeyword(s.borderBottomStyle()), g.border.bottom};
  ring.edges[3] = BorderEdge{s.borderLeftColor().resolve(currentColor), borderStyleKeyword(s.borderLeftStyle()), g.border.left};
  paintBorderRing(ctx.builder(), ring);
}

// The background of a box whose background became the canvas background: images only, positioned against the root
// element's box and painted over everything visible.
void paintCanvasBackground(PaintContext& ctx, const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, const BoxGeometry& g,
                           const style::ComputedStyle& s, gfx::Color currentColor) {
  const layout::LayoutObject* o = f.layoutObject();
  dom::Element* rootElement = ctx.view().document().documentElement();
  const layout::LayoutObject* rootObject = rootElement ? rootElement->layoutObject() : nullptr;
  BackgroundOptions options;
  options.paintColor = false;
  gfx::Rect root = g.borderBox;
  if (o && rootObject && rootObject != o && rootObject->isBox() && o->isBox()) {
    const auto& rootBox = static_cast<const layout::LayoutBox&>(*rootObject);
    layout::PhysicalOffset mine = layout::fragmentOffsetInRoot(static_cast<const layout::LayoutBox&>(*o), 0);
    layout::PhysicalOffset theirs = layout::fragmentOffsetInRoot(rootBox, 0);
    root = snappedRect(offset - (mine - theirs), rootBox.size());
  }
  options.positioningArea = root;
  options.paintingArea = viewportInLocalSpace(ctx).unionRect(root);
  paintBackground(ctx, f, offset, g, s, currentColor, options);
}

// Everything a box paints at its own place in Appendix E step 4 (block backgrounds) or, for inline boxes, step 7.
void paintDecorations(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  if (!o) return;
  const style::ComputedStyle& s = f.style();
  if (s.visibility() != style::EVisibility::Visible) return;
  BoxGeometry g = computeBoxGeometry(f, offset, s);
  if (g.borderBox.isEmpty()) return;
  gfx::BoxEdges shadow = boxShadowOutsets(s);
  gfx::Rect ink = g.borderBox;
  ink = gfx::Rect::fromEdges(ink.x - shadow.left, ink.y - shadow.top, ink.right() + shadow.right, ink.bottom() + shadow.bottom);
  bool propagated = backgroundPropagatedToCanvas(*o, ctx);
  if (!propagated && !ink.intersects(ctx.cullRectInLocalSpace())) return;
  gfx::Color current = s.color().resolve(gfx::Color::black());

  paintOuterShadows(ctx, s, g, current);
  if (propagated) paintCanvasBackground(ctx, f, offset, g, s, current);
  else paintBackground(ctx, f, offset, g, s, current, BackgroundOptions{});
  paintInsetShadows(ctx, s, g, current);
  paintBorders(ctx, f, s, g, current);
  paintColumnRules(ctx, f, offset);
}

// Phases Outline and SelfOutline: collapsed table borders (above the cell backgrounds), then the outline.
void paintAfterContent(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  if (!o) return;
  const style::ComputedStyle& s = f.style();
  if (s.visibility() != style::EVisibility::Visible) return;
  paintCollapsedBorders(ctx, f, offset);
  if (s.outlineStyle() == style::EOutlineStyle::None) return;
  BoxGeometry g = computeBoxGeometry(f, offset, s);
  if (g.borderBox.isEmpty()) return;
  float reach = outlineReach(s);
  if (!g.borderBox.inflated(reach, reach).intersects(ctx.cullRectInLocalSpace())) return;
  paintOutline(ctx, s, g.outer, s.color().resolve(gfx::Color::black()));
}

}  // namespace

void BoxPainter::paint(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  switch (phase) {
    case PaintPhase::BlockBackground: paintDecorations(f, offset, ctx); break;
    case PaintPhase::Outline:
    case PaintPhase::SelfOutline: paintAfterContent(f, offset, ctx); break;
    case PaintPhase::Float:
    case PaintPhase::Foreground:
    case PaintPhase::Mask:       // mask-border is the mask of the effect layer (paint-core calls renderMaskBorder)
    case PaintPhase::Overlay: break;
  }
}

// An inline box paints its decorations per line fragment with the inline content (Appendix E step 7). The stacking
// driver does not hand inline boxes the Outline phase, so their outline is painted here, with the box.
void InlineBoxPainter::paint(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (phase != PaintPhase::Foreground) return;
  paintDecorations(f, offset, ctx);
  paintAfterContent(f, offset, ctx);
}

}  // namespace web::paint
