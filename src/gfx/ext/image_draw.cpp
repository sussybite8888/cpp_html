// Owner: gfx-raster-core. Bitmap drawing: drawBitmap and the projective warp.
// Split out of canvas_ext.cpp by w0-lower-modules (moved verbatim).
#include "gfx/canvas_ext.h"
#include <algorithm>
#include <cmath>
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

void ExtCanvas::drawBitmap(const Bitmap& bitmap, const Rect& dest, const Rect& src, ImageSampling sampling, float opacity, BlendMode) {
  if (bitmap.isEmpty() || dest.isEmpty() || src.isEmpty()) return;
  // Resample the source rect into device space then composite.
  Rect deviceDest = impl_->state.transform.mapRect(dest);
  IntRect bounds = enclosingIntRect(deviceDest).intersection(impl_->state.clipBounds);
  if (bounds.isEmpty()) return;
  RefPtr<Bitmap> crop = bitmap.cropped(enclosingIntRect(src));
  RefPtr<Bitmap> scaled = crop->scaled(std::max(1, static_cast<int>(std::lround(deviceDest.width))),
                                       std::max(1, static_cast<int>(std::lround(deviceDest.height))),
                                       sampling != ImageSampling::Nearest);
  ::Canvas& surface = scratchCanvas(scaled->width(), scaled->height());
  surface.reset();
  surface.clear(::Color{0, 0, 0, 0});
  surface.putImageData(scaled->bytes(), scaled->width(), scaled->height(), 0, 0);
  target_->save();
  target_->resetTransform();
  target_->setGlobalAlpha(impl_->state.alpha * opacity);
  target_->drawCanvas(surface, std::round(deviceDest.x), std::round(deviceDest.y));
  target_->restore();
}

void ExtCanvas::drawBitmapProjective(const Bitmap& bitmap, const Transform& transform, float opacity, ImageSampling sampling) {
  // Projective warp is implemented by the gfx-canvas-ext package; fall back to
  // the affine part so content remains visible.
  Rect src(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height()));
  save();
  concatTransform(transform.toAffine());
  drawBitmap(bitmap, src, src, sampling, opacity);
  restore();
}

}  // namespace web::gfx
