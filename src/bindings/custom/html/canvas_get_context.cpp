// HTMLCanvasElement.getContext(DOMString contextId, optional any options = null) (HTML §4.12.5.1). The return type is the
// RenderingContext union; its members CanvasRenderingContext2D and ImageBitmapRenderingContext have no bindings yet
// (canvas2d), so "2d" and "bitmaprenderer" still throw NotSupportedError, as the generated stub did. Every other context
// id runs the algorithm: the engine has no WebGL or WebGPU (ARCHITECTURE.md §19), so "webgl", "webgl2" and "webgpu" fail
// context creation, which returns null (the WebGL specification's "Context Creation"; canvas2d/registration.h registers
// them as null factories), and an id the user agent does not support returns null (the "an unsupported value" row of
// the getContext table). Chrome answers null for all of these except "webgpu"
// (tests/probes/github-hero/getcontext.chrome.json); feature tests such as
// `c.getContext("webgl") || c.getContext("experimental-webgl")` rely on it and break when it throws.
#include "bindings/support/support.h"
#include "generated/bindings/wrapper_types.h"
#include "html/canvas/html_canvas_element.h"
#include "js/binding_support.h"
#include "js/exceptions.h"

namespace web::bindings::custom {

JSValue HTMLCanvasElement_getContext(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getContext' on 'HTMLCanvasElement': ";
  auto* canvas = support::thisAs<html::HTMLCanvasElement>(ctx, thisVal, &kHTMLCanvasElementWrapperTypeInfo, es);
  if (!canvas) return support::fail(ctx, es, false);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  String contextId = js::toDOMString(ctx, argv[0], es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return support::fail(ctx, es, false);
  }
  if (contextId == String("2d") || contextId == String("bitmaprenderer"))
    return support::throwNotSupported(ctx, "HTMLCanvasElement.getContext");
  // `options` is only read by the context creation of the types above (canvas2d's options parser); Chrome converts it
  // to its CanvasContextCreationAttributesModule dictionary before looking at the id, which is not modelled here.
  RefPtr<html::CanvasRenderingContext> context = canvas->getContext(contextId, es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return support::fail(ctx, es, false);
  }
  // Only the "2d" and "bitmaprenderer" factories create contexts, so a canvas reached from script never has one here.
  if (context) return support::throwNotSupported(ctx, "HTMLCanvasElement.getContext");
  return JS_NULL;
}

}  // namespace web::bindings::custom
