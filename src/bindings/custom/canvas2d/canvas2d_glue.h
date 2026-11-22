// Entry points of the canvas2d custom bindings (src/bindings/custom/canvas2d/canvas2d_custom.cpp) that other custom
// files call: HTMLCanvasElement.getContext lives in custom/html but its 2d and bitmaprenderer branches are canvas2d's.
#pragma once

#include "js/quickjs_interop.h"

namespace web::bindings::canvas2dglue {

// HTMLCanvasElement.getContext(contextId, options) (HTML §4.12.5.1): `thisVal` must be an HTMLCanvasElement.
JSValue htmlCanvasGetContext(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv);

}  // namespace web::bindings::canvas2dglue
