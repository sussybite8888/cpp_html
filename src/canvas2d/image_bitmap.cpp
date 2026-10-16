#include "canvas2d/image_bitmap.h"

#include <algorithm>

#include "canvas2d/canvas_image_source.h"

namespace web::canvas2d {

RefPtr<ImageBitmap> ImageBitmap::create(RefPtr<const gfx::Bitmap> pixels) { return adoptRef(new ImageBitmap(std::move(pixels))); }

RefPtr<Promise> createImageBitmap(const CanvasImageSource& source, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options) {
  auto reject = [](DOMExceptionCode code, const char* message) {
    RefPtr<Promise> p = Promise::create();
    p->rejectWithDOMException(code, message);
    return p;
  };
  ResolvedImageSource resolved = resolveCanvasImageSource(source);
  if (resolved.broken || !resolved.bitmap) return reject(DOMExceptionCode::InvalidStateError, "The image source is not usable.");
  gfx::IntRect rect(0, 0, resolved.bitmap->width(), resolved.bitmap->height());
  bool flipX = false, flipY = options.imageOrientation == "flipY";
  if (crop) {
    gfx::IntRect c = *crop;
    if (c.width == 0 || c.height == 0) return reject(DOMExceptionCode::IndexSizeError, "The crop rectangle has a zero dimension.");
    if (c.width < 0) { c.x += c.width; c.width = -c.width; flipX = true; }  // a negative size mirrors the crop
    if (c.height < 0) { c.y += c.height; c.height = -c.height; flipY = !flipY; }
    rect = c;
  }
  // Pixels outside the source are transparent black (HTML §8.9.1 step 5.4).
  RefPtr<gfx::Bitmap> out = makeRef<gfx::Bitmap>(rect.width, rect.height);
  for (int y = 0; y < rect.height; ++y)
    for (int x = 0; x < rect.width; ++x) {
      int sx = rect.x + (flipX ? rect.width - 1 - x : x), sy = rect.y + (flipY ? rect.height - 1 - y : y);
      if (sx >= 0 && sy >= 0 && sx < resolved.bitmap->width() && sy < resolved.bitmap->height()) out->setPixel(x, y, resolved.bitmap->pixel(sx, sy));
    }
  if (options.resizeWidth || options.resizeHeight) {
    double w = out->width(), h = out->height();
    double rw = options.resizeWidth ? *options.resizeWidth : w * (*options.resizeHeight) / h;
    double rh = options.resizeHeight ? *options.resizeHeight : h * (*options.resizeWidth) / w;
    if (rw >= 1 && rh >= 1) out = out->scaled(static_cast<int>(rw), static_cast<int>(rh), options.resizeQuality != "pixelated");
  }
  return Promise::resolved(WrappableRef::of(ImageBitmap::create(out).get()));
}

}  // namespace web::canvas2d
