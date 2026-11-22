#include "canvas2d/registration.h"

#include "canvas2d/bitmap_renderer.h"
#include "canvas2d/canvas_rendering_context_2d.h"
#include "canvas2d/offscreen_canvas.h"
#include "webapi/file/blob.h"

namespace web::canvas2d {

void registerCanvasContexts() {
  html::registerCanvasContextFactory("2d", [](html::HTMLCanvasElement& canvas, const html::CanvasContextAttributes& attributes) -> RefPtr<html::CanvasRenderingContext> {
    CanvasRenderingContext2DSettings settings;
    settings.alpha = attributes.alpha;
    settings.desynchronized = attributes.desynchronized;
    settings.colorSpace = attributes.colorSpace == "display-p3" ? PredefinedColorSpace::DisplayP3 : PredefinedColorSpace::Srgb;
    settings.colorType = attributes.colorType == "float16" ? CanvasColorType::Float16 : CanvasColorType::Unorm8;
    settings.willReadFrequently = attributes.willReadFrequently;
    return CanvasRenderingContext2D::create(canvas, settings);
  });
  html::registerCanvasContextFactory("bitmaprenderer", [](html::HTMLCanvasElement& canvas, const html::CanvasContextAttributes& attributes) -> RefPtr<html::CanvasRenderingContext> {
    return ImageBitmapRenderingContext::create(canvas, attributes.alpha);
  });
  // HTMLCanvasElement.toBlob() hands the encoded bytes to a File API Blob.
  html::setCanvasBlobFactory([](Bytes data, const String& mimeType) -> WrappableRef {
    RefPtr<webapi::Blob> blob = webapi::Blob::create(SharedBuffer::create(std::move(data)), mimeType);
    return WrappableRef::of(blob.get());
  });
  // HTMLCanvasElement.transferControlToOffscreen() (HTML §4.12.5): the OffscreenCanvas takes the canvas's size; the
  // element, now a placeholder, shows it through a bitmaprenderer context that mirrors the OffscreenCanvas.
  html::setOffscreenCanvasFactory([](html::HTMLCanvasElement& canvas) -> WrappableRef {
    RefPtr<OffscreenCanvas> offscreen = OffscreenCanvas::create(canvas.width(), canvas.height());
    ExceptionState es;
    RefPtr<html::CanvasRenderingContext> context = canvas.getContextWithAttributes("bitmaprenderer", html::CanvasContextAttributes(), es);
    auto* renderer = dynamic_cast<ImageBitmapRenderingContext*>(context.get());
    if (!renderer) return {};
    renderer->mirrorOffscreen(*offscreen);
    offscreen->setPlaceholder(renderer->weakPtr());
    return WrappableRef::of(offscreen.get());
  });
  for (const char* unsupported : {"webgl", "webgl2", "webgpu"})
    html::registerCanvasContextFactory(unsupported, [](html::HTMLCanvasElement&, const html::CanvasContextAttributes&) -> RefPtr<html::CanvasRenderingContext> { return nullptr; });
}

}  // namespace web::canvas2d
