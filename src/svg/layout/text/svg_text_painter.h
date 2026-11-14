// Painting, clipping outlines and hit testing of laid-out SVG text (docs/design/svg.md §4 "text via glyph runs";
// SVG 2 §11.10 painting text, §11.10.1 text decorations, CSS Masking 1 §5.1 text in clipPath).
#pragma once

#include "gfx/path.h"
#include "svg/layout/svg_text_hooks.h"
#include "svg/layout/text/svg_text_layout.h"

namespace web::svg {

// Paints the characters of `layout` (the layout of `text`) through `context`: solid fills as glyph runs (the text
// rasterizer's glyph masks and contrast, as Chrome draws text), other paints and strokes as glyph outlines through
// the SVG painter, and text-decoration lines with the decorating element's fill and stroke.
void paintSVGText(const SVGTextLayout& layout, SVGTextPaintContext& context);
// The union of the glyph outlines of the visible characters, in the text element's user space.
gfx::Path svgTextOutline(const SVGTextLayout& layout);
// The text content element whose character cell is under `user` and that pointer-events lets be hit (SVG 2 §15.6),
// the <text> element for a hit on its bounding box with pointer-events: bounding-box; null when none.
const SVGElement* hitTestSVGText(const SVGTextLayout& layout, gfx::DoublePoint user);

}  // namespace web::svg
