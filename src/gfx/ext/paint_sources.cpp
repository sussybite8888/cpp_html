// Owner: gfx-raster-core. Gradient and image paint sources for fills and strokes (fillPath, strokePath).
// Split out of canvas_ext.cpp by w0-lower-modules (moved verbatim).
#include "gfx/canvas_ext.h"
#include <algorithm>
#include <cmath>
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

void ExtCanvas::fillPath(const Path& p, const Paint& paint, FillRule rule) {
  if (p.isEmpty()) return;
  const char* ruleName = rule == FillRule::EvenOdd ? "evenodd" : "nonzero";
  if (paint.kind == Paint::Kind::Solid) {
    if (paint.color.isTransparent()) return;
    target_->setFillStyle(toCanvasColor(paint.color));
    ::Path2D path = p.toPath2D();
    target_->fill(path, ruleName);
    return;
  }
  // Non-solid paint: coverage mask from a scratch canvas, paint evaluated per
  // pixel, composited with drawCanvas (clip + alpha applied by cpp_canvas).
  Rect deviceBounds = impl_->state.transform.mapRect(p.bounds());
  IntRect bounds = enclosingIntRect(deviceBounds).intersection(impl_->state.clipBounds);
  if (bounds.isEmpty()) return;
  ::Canvas& mask = scratchCanvas(bounds.width, bounds.height);
  mask.reset();
  mask.clear(::Color{0, 0, 0, 0});
  AffineTransform local = AffineTransform::translation(-bounds.x, -bounds.y) * impl_->state.transform;
  applyTransform(mask, local);
  mask.setFillStyle(::Color{255, 255, 255, 255});
  ::Path2D path = p.toPath2D();
  mask.fill(path, ruleName);
  std::vector<uint8_t> coverage = mask.getImageData(0, 0, bounds.width, bounds.height);
  std::vector<uint8_t> out(coverage.size());
  for (int y = 0; y < bounds.height; ++y) {
    for (int x = 0; x < bounds.width; ++x) {
      size_t i = (static_cast<size_t>(y) * bounds.width + x) * 4;
      uint8_t cov = coverage[i + 3];
      if (!cov) continue;
      Color c;
      Point device(bounds.x + x + 0.5f, bounds.y + y + 0.5f);
      if (paint.kind == Paint::Kind::Gradient && paint.gradient) {
        c = paint.gradient->colorAtDevicePoint(device);
      } else if (paint.kind == Paint::Kind::Image && paint.image && !paint.image->isEmpty()) {
        auto inv = paint.imageTransform.inverse();
        Point ip = inv ? inv->map(device) : device;
        int ix = static_cast<int>(std::floor(ip.x)), iy = static_cast<int>(std::floor(ip.y));
        int w = paint.image->width(), h = paint.image->height();
        if (paint.repeatX) ix = ((ix % w) + w) % w;
        if (paint.repeatY) iy = ((iy % h) + h) % h;
        if (ix < 0 || iy < 0 || ix >= w || iy >= h) continue;
        c = paint.image->pixel(ix, iy);
      } else {
        c = paint.color;
      }
      out[i] = c.r8();
      out[i + 1] = c.g8();
      out[i + 2] = c.b8();
      out[i + 3] = static_cast<uint8_t>(c.a8() * cov / 255);
    }
  }
  ::Canvas& surface = scratchCanvas(bounds.width, bounds.height);
  surface.reset();
  surface.clear(::Color{0, 0, 0, 0});
  surface.putImageData(out, bounds.width, bounds.height, 0, 0);
  target_->save();
  target_->resetTransform();
  target_->drawCanvas(surface, static_cast<float>(bounds.x), static_cast<float>(bounds.y));
  target_->restore();
}

void ExtCanvas::strokePath(const Path& p, const Paint& paint, const StrokeStyle& style) {
  if (p.isEmpty() || style.width <= 0) return;
  target_->setLineWidth(style.width);
  target_->setLineCap(style.cap == LineCap::Round ? "round" : style.cap == LineCap::Square ? "square" : "butt");
  target_->setLineJoin(style.join == LineJoin::Round ? "round" : style.join == LineJoin::Bevel ? "bevel" : "miter");
  target_->setMiterLimit(style.miterLimit);
  target_->setLineDash(style.dash);
  target_->setLineDashOffset(style.dashOffset);
  Color c = paint.kind == Paint::Kind::Solid ? paint.color : (paint.gradient ? paint.gradient->colorAt(0.5f) : paint.color);
  target_->setStrokeStyle(toCanvasColor(c));
  ::Path2D path = p.toPath2D();
  target_->stroke(path);
  target_->setLineDash({});
}

}  // namespace web::gfx
