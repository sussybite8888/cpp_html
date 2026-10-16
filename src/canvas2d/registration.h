// Engine-initialisation entry point of the canvas2d module (docs/design/canvas2d.md §1). Called by initializeEngine()
// (w0-webapi-browser) before the first <canvas>.getContext().
#pragma once

namespace web::canvas2d {

// html::registerCanvasContextFactory for "2d" (CanvasRenderingContext2D) and "bitmaprenderer"
// (ImageBitmapRenderingContext); "webgl", "webgl2" and "webgpu" are registered as factories returning null (the
// engine has no GPU contexts, HTML §4.12.5.1 getContext then returns null). Idempotent.
void registerCanvasContexts();

}  // namespace web::canvas2d
