// Stub SVG foreign painter and geometry provider, registered by registerSVGPaint().
#include "svg/paint/svg_foreign_painter.h"

#include "generated/dom/element_names.h"
#include "svg/registration.h"

namespace web::svg {

void SVGForeignPainter::paint(const layout::LayoutObject&, layout::PhysicalOffset, paint::PaintPhase, paint::PaintContext&) {}

bool SVGForeignPainter::hitTest(const layout::LayoutObject&, gfx::LayoutPoint, const paint::HitTestRequest&, paint::HitTestResult&) {
  return false;
}

gfx::Rect SVGForeignPainter::inkOverflow(const layout::LayoutObject&) const { return {}; }

std::vector<gfx::DoubleQuad> SVGGeometryProvider::absoluteQuads(const layout::LayoutObject&) const { return {}; }

std::vector<gfx::DoubleQuad> SVGGeometryProvider::textQuads(const layout::LayoutObject&, const dom::Text&, uint32_t, uint32_t) const {
  return {};
}

void registerSVGPaint() {
  initWellKnownNames();
  static SVGForeignPainter painter;
  static SVGGeometryProvider provider;
  paint::registerForeignPainter(ns_names::kSVG, &painter);
  layout::registerForeignGeometryProvider(ns_names::kSVG, &provider);
}

}  // namespace web::svg
