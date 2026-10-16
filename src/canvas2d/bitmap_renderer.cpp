#include "canvas2d/bitmap_renderer.h"

namespace web::canvas2d {

RefPtr<ImageBitmapRenderingContext> ImageBitmapRenderingContext::create(html::HTMLCanvasElement& canvas, bool alpha, gfx::IntSize size) {
  RefPtr<ImageBitmapRenderingContext> context = adoptRef(new ImageBitmapRenderingContext(canvas, alpha));
  context->resize(size.width, size.height);
  return context;
}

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
}

void ImageBitmapRenderingContext::resize(int, int) {
  pixels_ = nullptr;
  didDraw();
}

}  // namespace web::canvas2d
