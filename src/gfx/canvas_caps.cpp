// Owner: gfx-raster-core. Backend capability bits (docs/cpp_canvas_capabilities.md §9).
#include "gfx/canvas_caps.h"

namespace web::gfx {

CanvasCaps capsFor(::Canvas&) {
  CanvasCaps caps;
#ifdef __EMSCRIPTEN__
  // Browser backend: full Canvas 2D (capabilities §9, "Browser" column).
  caps.hasBlendModes = caps.hasShadows = caps.hasFilters = caps.hasSmoothing = true;
  caps.drawCanvasAffine = caps.putImageReplaces = caps.cssColorStrings = caps.shapedText = true;
#endif
  return caps;
}

}  // namespace web::gfx
