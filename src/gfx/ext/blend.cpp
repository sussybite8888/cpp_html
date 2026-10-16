// Owner: gfx-effects-layers. Software blend modes (blendPixel).
// Split out of canvas_ext.cpp by w0-lower-modules (moved verbatim).
#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

Color ExtCanvas::blendPixel(Color src, Color dst, BlendMode mode) {
  if (mode == BlendMode::Normal || mode == BlendMode::SourceOver) return src.blendedOnto(dst);
  return src.blendedOnto(dst);  // other modes: gfx-canvas-ext package
}

}  // namespace web::gfx
