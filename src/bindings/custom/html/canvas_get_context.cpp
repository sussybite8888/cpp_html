// HTMLCanvasElement.getContext(DOMString contextId, optional any options = null) (HTML §4.12.5.1). The 2d and
// bitmaprenderer contexts, their creation dictionaries and the RenderingContext union result are canvas2d's
// (bindings/custom/canvas2d/canvas2d_custom.cpp); the engine has no WebGL or WebGPU (ARCHITECTURE.md §19), so "webgl",
// "webgl2" and "webgpu" fail context creation, which returns null (the WebGL specification's "Context Creation";
// canvas2d/registration.h registers them as null factories), and an id the user agent does not support returns null (the
// "an unsupported value" row of the getContext table). Chrome answers null for all of these except "webgpu"
// (tests/probes/github-hero/getcontext.chrome.json); feature tests such as
// `c.getContext("webgl") || c.getContext("experimental-webgl")` rely on it and break when it throws.
#include "bindings/custom/canvas2d/canvas2d_glue.h"
#include "generated/bindings/wrapper_types.h"

namespace web::bindings::custom {

JSValue HTMLCanvasElement_getContext(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return canvas2dglue::htmlCanvasGetContext(ctx, thisVal, argc, argv);
}

}  // namespace web::bindings::custom
