#include "canvas2d/canvas_rendering_context_2d.h"

namespace web::canvas2d {

RefPtr<CanvasRenderingContext2D> CanvasRenderingContext2D::create(html::HTMLCanvasElement& canvas, const CanvasRenderingContext2DSettings& settings,
                                                                  gfx::IntSize size) {
  return adoptRef(new CanvasRenderingContext2D(canvas, settings, size));
}

void CanvasRenderingContext2D::resize(int width, int height) {
  resizeBacking(width, height);
  didDraw();
}

}  // namespace web::canvas2d
