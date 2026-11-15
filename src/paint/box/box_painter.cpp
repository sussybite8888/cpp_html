// BoxPainter and InlineBoxPainter (docs/design/paint.md §4). The box's decorations are painted in CSS Backgrounds 3
// order (§7.1, "Painting order"): outer box-shadows, background color and images, inset box-shadows, then the border
// (border-image or border-style per side). Outlines, collapsed table borders and the focus ring paint after the
// content (phases Outline and SelfOutline); column rules with the box's own decorations. mask-border is not painted
// here: it is a mask of the box's effect layer (renderMaskBorder in border_image.h supplies its raster).
#include "paint/painters.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

#include "dom/document.h"
#include "layout/fragment/fragment_data.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/table/table_layout_algorithm.h"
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

bool isRowOrColumnDisplay(style::EDisplay d) {
  using D = style::EDisplay;
  return d == D::TableRow || d == D::TableRowGroup || d == D::TableHeaderGroup || d == D::TableFooterGroup || d == D::TableColumn ||
         d == D::TableColumnGroup;
}

// CSS Tables 3 §3: a table's background and borders go around its grid, not around the captions the fragment also holds.
BoxGeometry tableGridGeometry(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, const style::ComputedStyle& s) {
  BoxGeometry g = computeBoxGeometry(f, offset, s);
  const layout::PhysicalRect grid = layout::tableGridRect(f);
  if (grid.offset == layout::PhysicalOffset{} && grid.size == f.size()) return g;
  g.borderBox = snappedRect(offset + grid.offset, grid.size);
  g.border.left = std::min(g.border.left, g.borderBox.width);
  g.border.right = std::min(g.border.right, g.borderBox.width - g.border.left);
  g.border.top = std::min(g.border.top, g.borderBox.height);
  g.border.bottom = std::min(g.border.bottom, g.borderBox.height - g.border.top);
  g.outer = borderRoundedRect(s, g.borderBox, g.sides);
  g.paddingBox = g.outer.inset(g.border);
  g.contentBox = g.paddingBox.inset(g.padding);
  g.positioningBox = g.borderBox;
  return g;
}

// CSS 2.1 §17.5.1: the backgrounds of column groups, columns, row groups and rows are painted in the cells, each positioned against
// its own box and clipped to the cell, so that the gaps border-spacing leaves show the table's background and not the row's.
void paintTablePartBackgrounds(PaintContext& ctx, const layout::PhysicalBoxFragment& cellFragment, layout::PhysicalOffset offset,
                               const BoxGeometry& cellGeometry) {
  const layout::LayoutObject* o = cellFragment.layoutObject();
  if (!o || !o->isBox()) return;
  const auto& cell = static_cast<const layout::LayoutBox&>(*o);
  const layout::LayoutBox* table = layout::tableOfPart(cell);
  const layout::TableCellSlot* slot = layout::tableCellSlot(cell);
  const auto* data = table ? dynamic_cast<const layout::TableAlgorithmData*>(table->algorithmData()) : nullptr;
  const layout::PhysicalBoxFragment* tableFragment = table ? table->firstFragment() : nullptr;
  if (!slot || !data || !tableFragment) return;
  const layout::TableStructure& structure = data->structure;
  // Where the table's fragment is in the current space: the cell's offset less the cell's place in the table.
  const layout::PhysicalOffset tableOrigin = offset - (layout::fragmentOffsetInRoot(cell, 0) - layout::fragmentOffsetInRoot(*table, 0));
  const gfx::Color current = o->style().color().resolve(gfx::Color::black());
  auto paintPart = [&](const layout::LayoutBox& part, const layout::PhysicalRect& partRect) {
    const style::ComputedStyle& ps = part.style();
    if (ps.visibility() != style::EVisibility::Visible) return;
    BackgroundOptions options;
    options.positioningArea = snappedRect(tableOrigin + partRect.offset, partRect.size);
    options.paintingArea = cellGeometry.borderBox;
    if (!options.positioningArea->intersects(cellGeometry.borderBox)) return;
    paintBackground(ctx, cellFragment, offset, cellGeometry, ps, ps.color().resolve(current), options);
  };
  // Columns: only in a horizontal table, where the logical columns are the physical ones.
  const auto* tableData = dynamic_cast<const layout::TableFragmentData*>(tableFragment->extensionData());
  const bool horizontal = table->style().writingDirection().isHorizontal() && table->style().writingDirection().isLtr();
  if (tableData && horizontal && !tableData->columnOffsets.empty() && tableData->rowOffsets.size() >= 2) {
    const size_t columns = tableData->columnOffsets.size();
    const layout::LayoutUnit top = tableData->rowOffsets.front(), height = tableData->rowOffsets.back() - top;
    const size_t first = std::min<size_t>(slot->column, columns - 1), end = std::min<size_t>(std::max<size_t>(slot->endColumn(static_cast<uint32_t>(columns)), first + 1), columns);
    auto spanRect = [&](uint32_t start, uint32_t span) -> layout::PhysicalRect {
      const size_t a = std::min<size_t>(start, columns - 1), z = std::min<size_t>(static_cast<size_t>(start) + std::max<uint32_t>(span, 1), columns) - 1;
      const layout::LayoutUnit left = tableData->columnOffsets[a];
      return {{left, top}, {tableData->columnOffsets[std::max(a, z)] + tableData->columnWidths[std::max(a, z)] - left, height}};
    };
    for (bool groups : {true, false})
      for (const layout::TableColumnSlot& column : structure.columnSlots) {
        if (!column.box || column.isGroup != groups) continue;
        if (column.start >= end || column.start + std::max<uint32_t>(column.span, 1) <= first) continue;
        paintPart(*column.box, spanRect(column.start, column.span));
      }
  }
  auto fragmentRect = [&](const layout::LayoutBox* part) -> std::optional<layout::PhysicalRect> {
    const layout::PhysicalBoxFragment* pf = part ? part->firstFragment() : nullptr;
    if (!pf) return std::nullopt;
    return layout::PhysicalRect{layout::fragmentOffsetInRoot(*part, 0) - layout::fragmentOffsetInRoot(*table, 0), pf->size()};
  };
  if (slot->row < structure.rows.size()) {
    const layout::TableRowSlot& row = structure.rows[slot->row];
    if (row.section < structure.sections.size()) {
      const layout::LayoutBox* group = structure.sections[row.section].box;
      if (group && group != table)
        if (auto r = fragmentRect(group)) paintPart(*group, *r);
    }
    if (row.box)
      if (auto r = fragmentRect(row.box)) paintPart(*row.box, *r);
  }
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
  options.paintingArea = canvasAreaInLocalSpace(ctx).unionRect(root);
  paintBackground(ctx, f, offset, g, s, currentColor, options);
}

// Everything a box paints at its own place in Appendix E step 4 (block backgrounds) or, for inline boxes, step 7.
void paintDecorations(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  if (!o) return;
  const style::ComputedStyle& s = f.style();
  if (s.visibility() != style::EVisibility::Visible) return;
  if (isRowOrColumnDisplay(s.display())) return;   // painted in the cells (paintTablePartBackgrounds)
  const bool isTable = s.display() == style::EDisplay::Table || s.display() == style::EDisplay::InlineTable;
  BoxGeometry g = isTable ? tableGridGeometry(f, offset, s) : computeBoxGeometry(f, offset, s);
  if (g.borderBox.isEmpty()) return;
  gfx::BoxEdges shadow = boxShadowOutsets(s);
  gfx::Rect ink = g.borderBox;
  ink = gfx::Rect::fromEdges(ink.x - shadow.left, ink.y - shadow.top, ink.right() + shadow.right, ink.bottom() + shadow.bottom);
  bool propagated = backgroundPropagatedToCanvas(*o, ctx);
  if (!propagated && !ink.intersects(ctx.cullRectInLocalSpace())) return;
  gfx::Color current = s.color().resolve(gfx::Color::black());

  paintOuterShadows(ctx, s, g, current);
  if (s.display() == style::EDisplay::TableCell) paintTablePartBackgrounds(ctx, f, offset, g);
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

// The ring between the union of the rects grown by offset + width and the union grown by offset, as the cells of the grid the
// rect edges make: a right-angle region needs no boolean operations on paths.
void paintOutlineAroundRects(PaintContext& ctx, const style::ComputedStyle& s, const std::vector<gfx::Rect>& rects, gfx::Color currentColor) {
  if (s.outlineStyle() == style::EOutlineStyle::None || rects.empty()) return;
  gfx::Color color = s.outlineColor().resolve(currentColor);
  float width = s.outlineWidth(), offset = std::isfinite(s.outlineOffset()) ? s.outlineOffset() : 0;
  if (color.isTransparent() || !(width > 0) || !std::isfinite(width)) return;
  struct Box {
    float l, t, r, b;
  };
  auto grown = [&](float by) {
    std::vector<Box> out;
    for (const gfx::Rect& r : rects) {
      Box b{r.x - by, r.y - by, r.right() + by, r.bottom() + by};
      if (b.r > b.l && b.b > b.t) out.push_back(b);
    }
    return out;
  };
  const std::vector<Box> outer = grown(offset + width), inner = grown(offset);
  std::vector<float> xs, ys;
  for (const auto* set : {&outer, &inner})
    for (const Box& b : *set) {
      xs.push_back(b.l);
      xs.push_back(b.r);
      ys.push_back(b.t);
      ys.push_back(b.b);
    }
  for (auto* v : {&xs, &ys}) {
    std::sort(v->begin(), v->end());
    v->erase(std::unique(v->begin(), v->end()), v->end());
  }
  auto covered = [](const std::vector<Box>& set, float cx, float cy) {
    for (const Box& b : set)
      if (cx > b.l && cx < b.r && cy > b.t && cy < b.b) return true;
    return false;
  };
  gfx::Path path;
  for (size_t j = 0; j + 1 < ys.size(); ++j) {
    const float cy = (ys[j] + ys[j + 1]) / 2;
    float runStart = 0;
    bool inRun = false;
    for (size_t i = 0; i + 1 <= xs.size(); ++i) {
      const bool ring = i + 1 < xs.size() && covered(outer, (xs[i] + xs[i + 1]) / 2, cy) && !covered(inner, (xs[i] + xs[i + 1]) / 2, cy);
      if (ring && !inRun) {
        inRun = true;
        runStart = xs[i];
      } else if (!ring && inRun) {
        inRun = false;
        path.addRect(gfx::Rect(runStart, ys[j], xs[i] - runStart, ys[j + 1] - ys[j]));
      }
    }
  }
  if (path.isEmpty()) return;
  ctx.builder().fillPath(std::move(path), gfx::FillRule::NonZero, gfx::Paint::solid(color));
}

// An inline box paints its decorations per line fragment with the inline content (Appendix E step 7). Its outline paints in the
// Outline phase, after the text of the lines, and as one shape around the pieces on every line (CSS UI 4 §4.3: "the outline may
// be non-rectangular", Blink's OutlinePainter::PaintComplexOutline over the right-angle path of the line rects). The first piece
// of each containing block paints it.
void paintInlineOutline(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintContext& ctx) {
  const layout::LayoutObject* o = f.layoutObject();
  const style::ComputedStyle& s = f.style();
  if (!o || !o->isInline() || s.visibility() != style::EVisibility::Visible || s.outlineStyle() == style::EOutlineStyle::None) return;
  const auto& inlineObject = static_cast<const layout::LayoutInline&>(*o);
  const std::span<const layout::InlineFragmentRef> refs = inlineObject.fragmentRefs();
  // This piece's place among the refs, then the pieces that share its containing block fragment.
  struct Resolved {
    const layout::InlineFragmentRef* ref;
    layout::PhysicalRect rect;
    bool mine;
  };
  std::vector<Resolved> resolved;
  size_t self = refs.size();
  for (const layout::InlineFragmentRef& ref : refs) {
    layout::PhysicalRect rect;
    const layout::PhysicalFragment* piece = layout::resolveInlineFragmentRef(ref, &rect);
    if (!piece) continue;
    if (piece == &f && self == refs.size()) self = resolved.size();
    resolved.push_back({&ref, rect, piece == &f});
  }
  if (self == refs.size() || self >= resolved.size()) {
    paintAfterContent(f, offset, ctx);
    return;
  }
  const layout::PhysicalRect mine = resolved[self].rect;
  std::vector<layout::PhysicalRect> pieces;
  for (size_t i = 0; i < resolved.size(); ++i) {
    if (resolved[i].ref->containingBox != resolved[self].ref->containingBox || resolved[i].ref->fragmentIndex != resolved[self].ref->fragmentIndex)
      continue;
    if (i < self) return;   // an earlier piece of this containing block paints the group
    pieces.push_back(resolved[i].rect);
  }
  BoxGeometry g = computeBoxGeometry(f, offset, s);
  gfx::Color current = s.color().resolve(gfx::Color::black());
  if (pieces.size() <= 1) {
    if (!g.borderBox.isEmpty()) {
      float reach = outlineReach(s);
      if (g.borderBox.inflated(reach, reach).intersects(ctx.cullRectInLocalSpace())) paintOutline(ctx, s, g.outer, current);
    }
    return;
  }
  const layout::PhysicalOffset origin = offset - mine.offset;
  std::vector<gfx::Rect> rects;
  for (const layout::PhysicalRect& r : pieces) {
    if (r.isEmpty()) continue;
    rects.push_back(snappedRect(origin + r.offset, r.size));
  }
  if (s.outlineStyle() == style::EOutlineStyle::Auto || rects.size() > 32) {
    // The focus ring is drawn around each piece; so are too many pieces for the grid below.
    for (const gfx::Rect& r : rects) {
      gfx::RoundedRect ring;
      ring.rect = r;
      paintOutline(ctx, s, ring, current);
    }
    return;
  }
  paintOutlineAroundRects(ctx, s, rects, s.color().resolve(gfx::Color::black()));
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

void InlineBoxPainter::paint(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) {
  if (phase == PaintPhase::Foreground) paintDecorations(f, offset, ctx);
  else if (phase == PaintPhase::Outline) paintInlineOutline(f, offset, ctx);
}

}  // namespace web::paint
