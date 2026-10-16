#include "canvas2d/canvas_image_source.h"

#include "canvas2d/image_bitmap.h"
#include "canvas2d/offscreen_canvas.h"

namespace web::canvas2d {

ResolvedImageSource resolveCanvasImageSource(const CanvasImageSource& source) {
  ResolvedImageSource out;
  if (const auto* bitmap = std::get_if<RefPtr<ImageBitmap>>(&source)) {
    if (!*bitmap || (*bitmap)->isClosed()) {
      out.broken = true;
      return out;
    }
    out.bitmap = (*bitmap)->pixels();
  } else if (const auto* canvas = std::get_if<RefPtr<OffscreenCanvas>>(&source)) {
    if (*canvas) out.bitmap = (*canvas)->currentBitmap();
  }
  return out;
}

}  // namespace web::canvas2d
