#include "canvas2d/canvas_image_source.h"

#include <algorithm>

#include "canvas2d/image_bitmap.h"
#include "canvas2d/offscreen_canvas.h"
#include "canvas.h"
#include "gfx/canvas_ext.h"
#include "html/canvas/html_canvas_element.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_media_element.h"

namespace web::canvas2d {

ResolvedImageSource resolveCanvasImageSource(const ResolvedImageSource& source) { return source; }

RefPtr<const gfx::Bitmap> ResolvedImageSource::rasterize() const {
  if (bitmap) return bitmap;
  if (!vector) return nullptr;
  const int w = static_cast<int>(std::lround(width)), h = static_cast<int>(std::lround(height));
  if (w <= 0 || h <= 0 || static_cast<int64_t>(w) * h > (int64_t{1} << 26)) return nullptr;
  ::Canvas surface = ::Canvas::createVirtual(w, h);
  surface.clear(::Color{0, 0, 0, 0});
  gfx::ExtCanvas ext(surface);
  vector->draw(ext, gfx::Rect(0, 0, static_cast<float>(w), static_cast<float>(h)), gfx::Rect(0, 0, width, height), true, 0);
  return ext.readPixels(gfx::IntRect(0, 0, w, h));
}

ResolvedImageSource resolveImageSourceObject(const ImageBitmap* bitmap) {
  ResolvedImageSource out;
  if (!bitmap || bitmap->isClosed()) {
    out.broken = true;
    return out;
  }
  out.bitmap = bitmap->pixels();
  if (out.bitmap) {
    out.width = static_cast<float>(out.bitmap->width());
    out.height = static_cast<float>(out.bitmap->height());
  }
  out.originClean = bitmap->originClean();
  return out;
}

ResolvedImageSource resolveImageSourceObject(const OffscreenCanvas* canvas) {
  ResolvedImageSource out;
  // HTML §4.12.5.1.7: an OffscreenCanvas with a zero width or height throws InvalidStateError.
  if (!canvas || canvas->width() == 0 || canvas->height() == 0) {
    out.broken = true;
    return out;
  }
  out.bitmap = canvas->currentBitmap();
  out.width = static_cast<float>(canvas->width());
  out.height = static_cast<float>(canvas->height());
  out.originClean = canvas->originClean();
  return out;
}

ResolvedImageSource resolveImageSourceObject(const html::HTMLCanvasElement* canvas) {
  ResolvedImageSource out;
  if (!canvas || canvas->width() == 0 || canvas->height() == 0) {
    out.broken = true;
    return out;
  }
  out.bitmap = canvas->bitmap();  // null without a context: a transparent bitmap draws nothing
  out.width = static_cast<float>(canvas->width());
  out.height = static_cast<float>(canvas->height());
  out.originClean = canvas->originClean();
  return out;
}

ResolvedImageSource resolveImageSourceObject(const html::HTMLImageElement* element) {
  ResolvedImageSource out;
  if (!element) {
    out.broken = true;
    return out;
  }
  // HTML §4.12.5.1.7: a broken image throws InvalidStateError; an image that is not loaded (or not decodable yet) draws nothing.
  if (element->isBroken()) {
    out.broken = true;
    return out;
  }
  RefPtr<gfx::Image> image = element->image();
  if (!image) return out;
  const gfx::IntrinsicSize size = element->intrinsicSize();
  out.originClean = element->isCORSSameOrigin();
  if (image->isBitmap()) {
    out.bitmap = image->frameAt(0);
    if (!out.bitmap) return out;
    out.width = size.width ? *size.width : static_cast<float>(out.bitmap->width());
    out.height = size.height ? *size.height : static_cast<float>(out.bitmap->height());
  } else {
    out.vector = image;
    out.naturalSizeMissing = !size.width || !size.height;
    out.sizeless = !size.width && !size.height;
    out.aspectRatio = size.aspectRatio.value_or(0);
    out.width = size.width ? *size.width : size.height && size.aspectRatio ? *size.height * *size.aspectRatio : 300.0f;
    out.height = size.height ? *size.height : size.width && size.aspectRatio ? *size.width / *size.aspectRatio : 150.0f;
  }
  if (out.width <= 0 || out.height <= 0) {
    out.bitmap = nullptr;
    out.vector = nullptr;
  }
  return out;
}

ResolvedImageSource resolveImageSourceObject(const html::HTMLVideoElement*) {
  // No video decoding in this engine: a video never has a current frame to draw (HTML: readyState HAVE_NOTHING returns).
  return {};
}

}  // namespace web::canvas2d
