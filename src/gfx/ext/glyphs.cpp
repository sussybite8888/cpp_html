// Owner: gfx-raster-core. Glyph batches: drawGlyphs and strokeGlyphs.
// Split out of canvas_ext.cpp by w0-lower-modules (moved verbatim).
#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

void ExtCanvas::drawGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint) {
  Path batch;
  for (const GlyphDraw& g : glyphs)
    if (g.outline) batch.addPath(*g.outline, AffineTransform::translation(g.position.x, g.position.y));
  fillPath(batch, paint, FillRule::NonZero);
}

void ExtCanvas::strokeGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint, const StrokeStyle& style) {
  Path batch;
  for (const GlyphDraw& g : glyphs)
    if (g.outline) batch.addPath(*g.outline, AffineTransform::translation(g.position.x, g.position.y));
  strokePath(batch, paint, style);
}

}  // namespace web::gfx
