// Owner: gfx-effects-layers. Blur, filters and shadows.
// Split out of canvas_ext.cpp by w0-lower-modules (moved verbatim).
#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

void ExtCanvas::drawBoxShadow(const RoundedRect& box, const Shadow& shadow) {
  // Unblurred approximation until the canvas-ext package lands: offset,
  // spread, inset handled; blur ignored.
  RoundedRect r = box;
  r.rect.move(shadow.offset.x, shadow.offset.y);
  r.rect.inflate(shadow.spread, shadow.spread);
  save();
  if (shadow.inset) {
    clipRoundedRect(box);
    Path p;
    p.addRect(Rect(-1e6f, -1e6f, 2e6f, 2e6f));
    p.addRoundedRect(r);
    fillPath(p, Paint::solid(shadow.color), FillRule::EvenOdd);
  } else {
    clipOutRoundedRect(box);
    fillRoundedRect(r, Paint::solid(shadow.color));
  }
  restore();
}

void ExtCanvas::drawPathShadow(const Path& p, const Shadow& shadow, FillRule rule) {
  fillPath(p.transformed(AffineTransform::translation(shadow.offset.x, shadow.offset.y)), Paint::solid(shadow.color), rule);
}

void ExtCanvas::blur(Bitmap&, float, EdgeMode) {}

void ExtCanvas::applyFilters(Bitmap&, const FilterChain&) {}

}  // namespace web::gfx
