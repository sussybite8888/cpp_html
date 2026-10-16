#include "canvas2d/registration.h"

#include "canvas2d/bitmap_renderer.h"
#include "canvas2d/canvas_rendering_context_2d.h"

namespace web::canvas2d {

void registerCanvasContexts() {
  html::registerCanvasContextFactory("2d", [](html::HTMLCanvasElement& canvas, const html::CanvasContextAttributes& attributes) -> RefPtr<html::CanvasRenderingContext> {
    CanvasRenderingContext2DSettings settings;
    settings.alpha = attributes.alpha;
    settings.desynchronized = attributes.desynchronized;
    settings.colorSpace = attributes.colorSpace;
    settings.colorType = attributes.colorType;
    settings.willReadFrequently = attributes.willReadFrequently;
    return CanvasRenderingContext2D::create(canvas, settings);
  });
  html::registerCanvasContextFactory("bitmaprenderer", [](html::HTMLCanvasElement& canvas, const html::CanvasContextAttributes& attributes) -> RefPtr<html::CanvasRenderingContext> {
    return ImageBitmapRenderingContext::create(canvas, attributes.alpha);
  });
  for (const char* unsupported : {"webgl", "webgl2", "webgpu"})
    html::registerCanvasContextFactory(unsupported, [](html::HTMLCanvasElement&, const html::CanvasContextAttributes&) -> RefPtr<html::CanvasRenderingContext> { return nullptr; });
}

}  // namespace web::canvas2d
