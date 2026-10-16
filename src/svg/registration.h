// Engine-initialisation entry points of the svg module (docs/design/svg.md §1). Called by initializeEngine()
// (w0-webapi-browser) after registerHTMLElements() and before the first document is created.
#pragma once

namespace web::svg {

// dom::registerElementFactory for the SVG namespace: every SVG tag name creates its concrete element class and any
// other local name an SVGElement (SVG 2 §5.5 "unknown elements"). Idempotent.
void registerSVGElements();
// Layout: layout::registerLayoutObjectFactory(SVG namespace, ...) creating LayoutSVGRoot for outermost <svg> elements
// (layout/layout_svg_root.cpp). Idempotent.
void registerSVGLayout();
// Paint and geometry: paint::registerForeignPainter and layout::registerForeignGeometryProvider for the SVG
// namespace (paint/svg_foreign_painter.cpp). Idempotent.
void registerSVGPaint();
// loader::setSVGImageFactory(...) producing SVGImage objects (svg_image.cpp). Idempotent.
void registerSVGImages();
// Everything above, in that order.
void registerSVGModule();

}  // namespace web::svg
