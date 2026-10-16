#include "canvas2d/offscreen_canvas.h"

#include <algorithm>

#include "codec/png.h"

namespace web::canvas2d {

RefPtr<OffscreenCanvasRenderingContext2D> OffscreenCanvasRenderingContext2D::create(OffscreenCanvas& canvas, const CanvasRenderingContext2DSettings& settings) {
  RefPtr<OffscreenCanvasRenderingContext2D> context = adoptRef(new OffscreenCanvasRenderingContext2D(canvas, settings));
  context->resize(static_cast<int>(std::min(canvas.width(), 1u << 20)), static_cast<int>(std::min(canvas.height(), 1u << 20)));
  return context;
}

RefPtr<OffscreenCanvas> OffscreenCanvas::create(unsigned width, unsigned height) { return adoptRef(new OffscreenCanvas(width, height)); }

void OffscreenCanvas::setWidth(unsigned width) {
  width_ = width;
  if (context_) context_->resize(static_cast<int>(std::min(width_, 1u << 20)), static_cast<int>(std::min(height_, 1u << 20)));
}

void OffscreenCanvas::setHeight(unsigned height) {
  height_ = height;
  if (context_) context_->resize(static_cast<int>(std::min(width_, 1u << 20)), static_cast<int>(std::min(height_, 1u << 20)));
}

RefPtr<OffscreenCanvasRenderingContext2D> OffscreenCanvas::getContext2D(const CanvasRenderingContext2DSettings& settings) {
  if (!context_) context_ = OffscreenCanvasRenderingContext2D::create(*this, settings);
  return context_;
}

RefPtr<const gfx::Bitmap> OffscreenCanvas::currentBitmap() const {
  if (context_) return context_->bitmap();
  if (width_ == 0 || height_ == 0 || static_cast<uint64_t>(width_) * height_ > (uint64_t{1} << 27)) return nullptr;
  return makeRef<gfx::Bitmap>(static_cast<int>(width_), static_cast<int>(height_));
}

RefPtr<ImageBitmap> OffscreenCanvas::transferToImageBitmap(ExceptionState& es) {
  if (!context_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The canvas has no rendering context.");
    return nullptr;
  }
  RefPtr<const gfx::Bitmap> pixels = context_->bitmap();
  RefPtr<ImageBitmap> result = ImageBitmap::create(pixels ? RefPtr<const gfx::Bitmap>(pixels->clone()) : nullptr);
  context_->clearBitmap();
  return result;
}

RefPtr<Promise> OffscreenCanvas::convertToBlob(const ImageEncodeOptions&) {
  RefPtr<const gfx::Bitmap> pixels = currentBitmap();
  if (!pixels) {
    RefPtr<Promise> p = Promise::create();
    p->rejectWithDOMException(DOMExceptionCode::IndexSizeError, "The canvas has no pixels.");
    return p;
  }
  return Promise::resolved(codec::encodePng(*pixels));
}

}  // namespace web::canvas2d
