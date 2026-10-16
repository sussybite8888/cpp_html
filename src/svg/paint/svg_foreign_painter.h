// SVG's implementations of paint::ForeignPainter and layout::ForeignGeometryProvider (docs/design/svg.md §3-§4).
// Owner after wave 0: svg-layout-paint (paint, hit testing, ink overflow, absoluteQuads) and svg-text (textQuads).
#pragma once

#include "layout/foreign_layout.h"
#include "paint/foreign_paint.h"

namespace web::svg {

// Paints and hit-tests the subtree of a LayoutSVGRoot into the page's display list. Wave 0 paints nothing, hits
// nothing and reports empty ink overflow.
class SVGForeignPainter final : public paint::ForeignPainter {
 public:
  void paint(const layout::LayoutObject& root, layout::PhysicalOffset, paint::PaintPhase, paint::PaintContext&) override;
  bool hitTest(const layout::LayoutObject& root, gfx::LayoutPoint localPoint, const paint::HitTestRequest&,
               paint::HitTestResult&) override;
  gfx::Rect inkOverflow(const layout::LayoutObject& root) const override;
};

// CSSOM View / layout JSON geometry for SVG objects, which have no CSS fragments. absoluteQuads returns the
// stroke-free object bounding box mapped through the CTM; textQuads the per-run rects of SVG text. Wave 0 returns
// no quads.
class SVGGeometryProvider final : public layout::ForeignGeometryProvider {
 public:
  std::vector<gfx::DoubleQuad> absoluteQuads(const layout::LayoutObject&) const override;
  std::vector<gfx::DoubleQuad> textQuads(const layout::LayoutObject&, const dom::Text&, uint32_t start, uint32_t end) const override;
};

}  // namespace web::svg
