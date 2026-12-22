#include "canvas2d/bitmap_renderer.h"

#include "canvas2d/offscreen_canvas.h"

namespace web::canvas2d {

RefPtr<ImageBitmapRenderingContext> ImageBitmapRenderingContext::create(html::HTMLCanvasElement& canvas, bool alpha, gfx::IntSize size) {
  RefPtr<ImageBitmapRenderingContext> context = adoptRef(new ImageBitmapRenderingContext(&canvas, nullptr, alpha));
  context->resize(size.width, size.height);
  return context;
}

RefPtr<ImageBitmapRenderingContext> ImageBitmapRenderingContext::createForOffscreen(OffscreenCanvas& canvas, bool alpha) {
  return adoptRef(new ImageBitmapRenderingContext(nullptr, &canvas, alpha));
}

std::variant<RefPtr<html::HTMLCanvasElement>, RefPtr<OffscreenCanvas>> ImageBitmapRenderingContext::canvas() const {
  if (element_) return RefPtr<html::HTMLCanvasElement>(element_);
  return RefPtr<OffscreenCanvas>(offscreen_);
}

const ScriptWrappable* ImageBitmapRenderingContext::wrapperOwner() const {
  if (element_) return element_;
  return offscreen_;
}

// HTML §4.12.5.1.16 transferFromImageBitmap: the bitmap's pixels move into the context and the bitmap is closed (its
// width and height become 0); null replaces the displayed pixels with transparent black.
void ImageBitmapRenderingContext::transferFromImageBitmap(RefPtr<ImageBitmap> bitmap, ExceptionState& es) {
  if (!bitmap) {
    pixels_ = nullptr;
  } else if (bitmap->isClosed()) {
    return es.throwDOMException(DOMExceptionCode::InvalidStateError, "The ImageBitmap has been closed.");
  } else {
    pixels_ = bitmap->pixels();
    bitmap->close();
  }
  didDraw();
  if (element_) element_->didDraw();
  if (offscreen_) offscreen_->contentDidChange();  // a placeholder <canvas> shows the new frame
}

RefPtr<const gfx::Bitmap> ImageBitmapRenderingContext::bitmap() const { return mirrored_ ? mirrored_->currentBitmap() : pixels_; }

void ImageBitmapRenderingContext::mirrorOffscreen(OffscreenCanvas& offscreen) { mirrored_ = RefPtr<OffscreenCanvas>(&offscreen); }

void ImageBitmapRenderingContext::offscreenDidDraw() {
  didDraw();
  if (element_) element_->didDraw();
}

void ImageBitmapRenderingContext::resize(int width, int height) {
  elementSize_ = gfx::IntSize(width, height);
  if (mirrored_) return;  // the placeholder's pixels are the OffscreenCanvas's
  pixels_ = nullptr;
  didDraw();
}

}  // namespace web::canvas2d
