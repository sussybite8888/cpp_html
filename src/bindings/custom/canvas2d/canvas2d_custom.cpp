// Hand-written members of the canvas interfaces the generator cannot express:
//   * HTMLCanvasElement.getContext and OffscreenCanvas.getContext (the RenderingContext unions, `any options` converted to
//     the creation dictionary of the requested context type, HTML §4.12.5.1 / §4.12.5.2);
//   * the ImageData constructor (it keeps the caller's array) and ImageData.data (the same typed array on every read);
//   * createImageBitmap (the ImageBitmapSource union, overloads with a crop rectangle, a promise result).
#include <memory>

#include "bindings/custom/canvas2d/canvas2d_glue.h"
#include "bindings/support/support.h"
#include "browser/frame.h"
#include "browser/window.h"
#include "canvas2d/bitmap_renderer.h"
#include "canvas2d/canvas_rendering_context_2d.h"
#include "canvas2d/image_bitmap.h"
#include "canvas2d/image_data.h"
#include "canvas2d/offscreen_canvas.h"
#include "dom/document.h"
#include "generated/bindings/canvas2d/conversions.h"
#include "generated/bindings/dom/conversions.h"
#include "generated/bindings/wrapper_types.h"
#include "html/canvas/html_canvas_element.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_media_element.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "webapi/file/blob.h"

namespace web::bindings {
namespace {

using canvas2d::CanvasRenderingContext2DSettings;
using canvas2d::ImageBitmapRenderingContextSettings;

// A placeholder <canvas> takes the size of its OffscreenCanvas's frame after the next rendering update: an animation
// frame callback that posts a task, so this update's callbacks still read the old size (Chrome).
void commitAfterRendering(dom::Document& document, std::function<void()> commit) {
  auto* frame = dynamic_cast<browser::Frame*>(document.host());
  browser::Window* window = frame ? frame->windowIfExists() : nullptr;
  if (!window) return commit();
  RefPtr<dom::Document> keep(&document);
  window->requestAnimationFrame(browser::NativeFrameRequestCallback::create([keep, commit = std::move(commit)](double) {
    keep->eventLoop().postTask(TaskSource::Rendering, commit, &keep->taskGroup());
  }));
}

// `options` of getContext: null / undefined are the empty dictionary, any other value is converted to the dictionary
// of the context type (a non-object is a TypeError, WebIDL §3.2.17).
template <class Settings>
Settings contextSettings(JSContext* ctx, int argc, JSValueConst* argv, ExceptionState& es) {
  Settings settings;
  if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) DictionaryTraits<Settings>::fromJS(ctx, argv[1], settings, es);
  return settings;
}

JSValue wrap(JSContext* ctx, JSValueConst thisVal, ScriptWrappable* object) {
  return object ? js::toJS(support::relevantRealm(ctx, thisVal), object) : JS_NULL;
}

// A JS value that implements `type` as a native C++ object, else null.
template <class T>
T* nativeOf(JSContext* ctx, JSValueConst v, const js::WrapperTypeInfo* type) {
  return static_cast<T*>(support::unwrapInterface(ctx, v, type));
}

// One roundRect radius: (unrestricted double or DOMPointInit).
canvas2d::RoundRectRadius radiusOf(JSContext* ctx, JSValueConst item, ExceptionState& es) {
  if (JS_IsObject(item)) {
    dom::DOMPointInit point;
    DictionaryTraits<dom::DOMPointInit>::fromJS(ctx, item, point, es);
    return point;
  }
  return js::toDouble(ctx, item, false, es);
}

// `radii` of roundRect: (unrestricted double or DOMPointInit or sequence<(unrestricted double or DOMPointInit)>) = 0
// (WebIDL §3.2.24 union conversion: an iterable object is the sequence, any other object the dictionary).
canvas2d::RoundRectRadii radiiOf(JSContext* ctx, int argc, JSValueConst* argv, ExceptionState& es) {
  canvas2d::RoundRectRadii out;
  if (argc <= 4 || JS_IsUndefined(argv[4])) {
    out.push_back(0.0);
    return out;
  }
  JSValueConst v = argv[4];
  if (JS_IsObject(v)) {
    int iterable = support::hasIteratorMethod(ctx, v, es);
    if (iterable < 0) return out;
    if (iterable == 1) return js::toSequence<canvas2d::RoundRectRadius>(ctx, v, &radiusOf, es);
  }
  out.push_back(radiusOf(ctx, v, es));
  return out;
}

// roundRect(x, y, w, h, radii = 0) of CanvasPath, for the three interfaces that include the mixin (the union default
// `0` cannot be spelled by the generator).
template <class T>
JSValue roundRect(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, const js::WrapperTypeInfo* type, const char* prefix) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<T>(ctx, thisVal, type, es);
  if (!self) return js::throwException(ctx, es);
  if (argc < 4) return support::throwNotEnoughArguments(ctx, prefix, 4, argc);
  double v[4];
  for (int i = 0; i < 4; ++i) {
    v[i] = js::toDouble(ctx, argv[i], false, es);
    if (es.hadException()) break;
  }
  canvas2d::RoundRectRadii radii;
  if (!es.hadException()) radii = radiiOf(ctx, argc, argv, es);
  if (!es.hadException()) static_cast<canvas2d::CanvasPath*>(self)->roundRect(v[0], v[1], v[2], v[3], radii, es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  return JS_UNDEFINED;
}

// The JS side of the IDL callback BlobCallback (HTML §4.12.5): the function is a realm root held outside the wrappers.
class JSBlobCallback final : public html::BlobCallback {
 public:
  JSBlobCallback(js::Realm& realm, js::ScriptValue function) : realm_(&realm), runtime_(&realm.runtime()), function_(std::move(function)) {}

  void call(WrappableRef blob) override {
    if (!js::Runtime::isLive(runtime_) || !runtime_->isRealmAlive(realm_) || !realm_->isAlive()) return;
    js::Realm& realm = *realm_;
    JSContext* ctx = js::context(realm);
    js::Realm::Scope scope(realm);
    JSValue argument = blob.object ? js::toJS(realm, blob.object) : JS_NULL;
    JSValue fn = js::dupSlot(ctx, function_.slot());
    JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 1, &argument);
    if (JS_IsException(result)) js::reportPendingException(ctx);
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, argument);
  }

 private:
  js::Realm* realm_;
  js::Runtime* runtime_;
  js::ScriptValue function_;
};

}  // namespace

namespace canvas2dglue {

JSValue htmlCanvasGetContext(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getContext' on 'HTMLCanvasElement': ";
  auto* canvas = support::thisAs<html::HTMLCanvasElement>(ctx, thisVal, &kHTMLCanvasElementWrapperTypeInfo, es);
  if (!canvas) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  String contextId = js::toDOMString(ctx, argv[0], es);
  html::CanvasContextAttributes attributes;
  if (!es.hadException()) {
    if (contextId == String("2d")) {
      CanvasRenderingContext2DSettings s = contextSettings<CanvasRenderingContext2DSettings>(ctx, argc, argv, es);
      attributes.alpha = s.alpha;
      attributes.desynchronized = s.desynchronized;
      attributes.colorSpace = canvas2d::toString(s.colorSpace);
      attributes.colorType = canvas2d::toString(s.colorType);
      attributes.willReadFrequently = s.willReadFrequently;
    } else if (contextId == String("bitmaprenderer")) {
      attributes.alpha = contextSettings<ImageBitmapRenderingContextSettings>(ctx, argc, argv, es).alpha;
    }
  }
  RefPtr<html::CanvasRenderingContext> context;
  if (!es.hadException()) context = canvas->getContextWithAttributes(contextId, attributes, es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  return wrap(ctx, thisVal, context.get());
}

}  // namespace canvas2dglue

namespace custom {

// undefined toBlob(BlobCallback callback, optional DOMString type = "image/png", optional any quality) (HTML §4.12.5): `quality`
// only counts when it is a number; the callback runs from a task.
JSValue HTMLCanvasElement_toBlob(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'toBlob' on 'HTMLCanvasElement': ";
  auto* canvas = support::thisAs<html::HTMLCanvasElement>(ctx, thisVal, &kHTMLCanvasElementWrapperTypeInfo, es);
  if (!canvas) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  if (!JS_IsFunction(ctx, argv[0])) {
    es.throwTypeError("The callback provided as parameter 1 is not a function.");
  }
  String type = "image/png";
  std::optional<double> quality;
  if (!es.hadException() && argc > 1 && !JS_IsUndefined(argv[1])) type = js::toDOMString(ctx, argv[1], es);
  if (!es.hadException() && argc > 2 && JS_IsNumber(argv[2])) quality = js::toDouble(ctx, argv[2], false, es);
  if (!es.hadException()) {
    js::Realm* realm = js::realmFor(ctx);
    if (realm) canvas->toBlobWithQuality(adoptRef(new JSBlobCallback(*realm, js::copyValue(ctx, argv[0]))), type, quality, es);
  }
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  return JS_UNDEFINED;
}

// OffscreenCanvas transferControlToOffscreen() (HTML §4.12.5).
JSValue HTMLCanvasElement_transferControlToOffscreen(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst*) {
  (void)argc;
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* canvas = support::thisAs<html::HTMLCanvasElement>(ctx, thisVal, &kHTMLCanvasElementWrapperTypeInfo, es);
  if (!canvas) return js::throwException(ctx, es);
  ScriptWrappable* offscreen = canvas->transferControlToOffscreen(es);
  if (es.hadException()) {
    support::prefixException(es, "Failed to execute 'transferControlToOffscreen' on 'HTMLCanvasElement': ");
    return js::throwException(ctx, es);
  }
  return wrap(ctx, thisVal, offscreen);
}

JSValue CanvasRenderingContext2D_roundRect(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return roundRect<canvas2d::CanvasRenderingContext2D>(ctx, thisVal, argc, argv, &kCanvasRenderingContext2DWrapperTypeInfo,
                                                       "Failed to execute 'roundRect' on 'CanvasRenderingContext2D': ");
}
JSValue OffscreenCanvasRenderingContext2D_roundRect(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return roundRect<canvas2d::OffscreenCanvasRenderingContext2D>(ctx, thisVal, argc, argv, &kOffscreenCanvasRenderingContext2DWrapperTypeInfo,
                                                                "Failed to execute 'roundRect' on 'OffscreenCanvasRenderingContext2D': ");
}
JSValue Path2D_roundRect(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return roundRect<canvas2d::Path2D>(ctx, thisVal, argc, argv, &kPath2DWrapperTypeInfo, "Failed to execute 'roundRect' on 'Path2D': ");
}

// OffscreenRenderingContext? getContext(OffscreenRenderingContextId contextId, optional any options = null)
JSValue OffscreenCanvas_getContext(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getContext' on 'OffscreenCanvas': ";
  auto* canvas = support::thisAs<canvas2d::OffscreenCanvas>(ctx, thisVal, &kOffscreenCanvasWrapperTypeInfo, es);
  if (!canvas) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  canvas2d::OffscreenRenderingContextId id{};
  if (EnumTraits<canvas2d::OffscreenRenderingContextId>::fromJS(ctx, argv[0], id, es, true) != 1) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  if (canvas->isDetached()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The OffscreenCanvas has been transferred.");
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  canvas2d::setPlaceholderCommitScheduler(&commitAfterRendering);  // frames are only pushed by a context
  ScriptWrappable* result = nullptr;
  switch (id) {
    case canvas2d::OffscreenRenderingContextId::N2d: {
      CanvasRenderingContext2DSettings s = contextSettings<CanvasRenderingContext2DSettings>(ctx, argc, argv, es);
      if (!es.hadException()) result = canvas->getContext2D(s).get();
      break;
    }
    case canvas2d::OffscreenRenderingContextId::Bitmaprenderer: {
      ImageBitmapRenderingContextSettings s = contextSettings<ImageBitmapRenderingContextSettings>(ctx, argc, argv, es);
      if (!es.hadException()) result = canvas->getBitmapRenderer(s).get();
      break;
    }
    default: break;  // "webgl", "webgl2", "webgpu": the engine has no GPU contexts (context creation fails: null)
  }
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  return wrap(ctx, thisVal, result);
}

// new ImageData(sw, sh, settings) and new ImageData(data, sw, sh, settings) (HTML §4.12.5.1.14). The second form uses
// the caller's Uint8ClampedArray or Float16Array itself: `data` returns it and later writes to it are seen. The overload
// is chosen by the first argument (WebIDL §3.6): one of the two array types, else a number.
JSValue ImageData_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "ImageData");
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to construct 'ImageData': ";
  auto fail = [&]() {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  };
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  const int type = JS_IsObject(argv[0]) ? JS_GetTypedArrayType(argv[0]) : -1;
  const bool overData = type == JS_TYPED_ARRAY_UINT8C || type == JS_TYPED_ARRAY_FLOAT16;
  uint32_t numbers[2] = {0, 0};  // sw and sh of the first form, sw and sh? of the second
  std::optional<uint32_t> height;
  numbers[0] = js::toUnsignedLong(ctx, argv[overData ? 1 : 0], js::IntegerConversion::Normal, es);
  if (es.hadException()) return fail();
  if (!overData) numbers[1] = js::toUnsignedLong(ctx, argv[1], js::IntegerConversion::Normal, es);
  else if (argc > 2 && !JS_IsUndefined(argv[2])) height = js::toUnsignedLong(ctx, argv[2], js::IntegerConversion::Normal, es);
  if (es.hadException()) return fail();
  canvas2d::ImageDataSettings settings;
  const int settingsIndex = overData ? 3 : 2;
  if (argc > settingsIndex && !JS_IsUndefined(argv[settingsIndex]) && !JS_IsNull(argv[settingsIndex]))
    DictionaryTraits<canvas2d::ImageDataSettings>::fromJS(ctx, argv[settingsIndex], settings, es);
  if (es.hadException()) return fail();
  RefPtr<canvas2d::ImageData> image;
  if (!overData) {
    image = canvas2d::ImageData::create(numbers[0], numbers[1], settings, es);
  } else {
    const bool wantsFloat = settings.pixelFormat == canvas2d::ImageDataPixelFormat::RgbaFloat16;
    if (wantsFloat != (type == JS_TYPED_ARRAY_FLOAT16)) {
      es.throwDOMException(DOMExceptionCode::InvalidStateError, type == JS_TYPED_ARRAY_FLOAT16 ? "Float16Array must use rgba-float16 pixelFormat."
                                                                                         : "Uint8ClampedArray must use rgba-unorm8 pixelFormat.");
      return fail();
    }
    size_t offset = 0, length = 0, size = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(ctx, argv[0], &offset, &length, nullptr);
    if (JS_IsException(buffer)) return JS_EXCEPTION;  // detached: the engine's TypeError
    const uint8_t* bytes = JS_GetArrayBuffer(ctx, &size, buffer);
    Bytes data;
    if (bytes && offset + length <= size) data.assign(bytes + offset, bytes + offset + length);
    JS_FreeValue(ctx, buffer);
    image = canvas2d::ImageData::create(std::move(data), numbers[0], height, settings, es);
    if (image) js::setSlot(image->dataArraySlot(), ctx, argv[0]);
  }
  if (es.hadException()) return fail();
  return support::constructed(ctx, newTarget, kImageDataWrapperTypeInfo, image);
}

// readonly attribute ImageDataArray data (HTML §4.12.5.1.14): the array the object was constructed over, else one of the
// pixel format created on the first read; the same one on every read. It is the source of truth from then on: ImageData
// reads the pixels back from it (ImageData::data() const), so writes to it reach putImageData and createImageBitmap.
JSValue ImageData_get_data(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<canvas2d::ImageData>(ctx, thisVal, &kImageDataWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (!self->dataArraySlot().isEmpty()) return js::dupSlot(ctx, self->dataArraySlot());
  const Bytes& bytes = self->data();
  JSValue buffer = JS_NewArrayBufferCopy(ctx, bytes.data(), bytes.size());
  if (JS_IsException(buffer)) return buffer;
  const bool half = self->pixelFormat() == canvas2d::ImageDataPixelFormat::RgbaFloat16;
  JSValue array = JS_NewTypedArray(ctx, 1, &buffer, half ? JS_TYPED_ARRAY_FLOAT16 : JS_TYPED_ARRAY_UINT8C);
  JS_FreeValue(ctx, buffer);
  if (JS_IsException(array)) return array;
  js::setSlot(self->dataArraySlot(), ctx, array);
  return array;
}

// Promise<ImageBitmap> createImageBitmap(ImageBitmapSource image, optional ImageBitmapOptions options = {});
// Promise<ImageBitmap> createImageBitmap(ImageBitmapSource image, long sx, long sy, long sw, long sh, optional ImageBitmapOptions options = {});
// (WindowOrWorkerGlobalScope, HTML §8.9.1). Conversion failures reject the promise (WebIDL §3.6.9).
JSValue Window_createImageBitmap(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'createImageBitmap' on 'Window': ";
  js::Realm& realm = support::relevantRealm(ctx, thisVal);
  auto settle = [&](RefPtr<Promise> promise) { return js::toJSPromise(realm, *promise); };
  auto fail = [&]() {
    support::prefixException(es, prefix);
    return settle(Promise::rejected(PromiseRejection::from(es)));
  };
  if (argc < 1) {
    support::notEnoughArguments(es, prefix, 1, argc);
    return fail();
  }
  if (argc == 3 || argc == 4) {  // no overload takes a partial crop rectangle
    es.throwTypeError("No function was found that matched the signature provided.");
    return fail();
  }
  std::optional<gfx::IntRect> crop;
  canvas2d::ImageBitmapOptions options;
  int optionsIndex = 1;
  if (argc >= 5) {
    int32_t v[4];
    for (int i = 0; i < 4; ++i) {
      v[i] = js::toLong(ctx, argv[1 + i], js::IntegerConversion::Normal, es);
      if (es.hadException()) return fail();
    }
    crop = gfx::IntRect(v[0], v[1], v[2], v[3]);
    optionsIndex = 5;
  }
  if (argc > optionsIndex && !JS_IsUndefined(argv[optionsIndex])) {
    DictionaryTraits<canvas2d::ImageBitmapOptions>::fromJS(ctx, argv[optionsIndex], options, es);
    if (es.hadException()) return fail();
  }
  JSValueConst source = argv[0];
  if (auto* e = nativeOf<html::HTMLImageElement>(ctx, source, &kHTMLImageElementWrapperTypeInfo))
    return settle(canvas2d::createImageBitmap(canvas2d::resolveImageSourceObject(e), crop, options));
  if (auto* e = nativeOf<html::HTMLVideoElement>(ctx, source, &kHTMLVideoElementWrapperTypeInfo))
    return settle(canvas2d::createImageBitmap(canvas2d::resolveImageSourceObject(e), crop, options));
  if (auto* e = nativeOf<html::HTMLCanvasElement>(ctx, source, &kHTMLCanvasElementWrapperTypeInfo))
    return settle(canvas2d::createImageBitmap(canvas2d::resolveImageSourceObject(e), crop, options));
  if (auto* e = nativeOf<canvas2d::ImageBitmap>(ctx, source, &kImageBitmapWrapperTypeInfo))
    return settle(canvas2d::createImageBitmap(canvas2d::resolveImageSourceObject(e), crop, options));
  if (auto* e = nativeOf<canvas2d::OffscreenCanvas>(ctx, source, &kOffscreenCanvasWrapperTypeInfo))
    return settle(canvas2d::createImageBitmap(canvas2d::resolveImageSourceObject(e), crop, options));
  if (auto* e = nativeOf<canvas2d::ImageData>(ctx, source, &kImageDataWrapperTypeInfo))
    return settle(canvas2d::createImageBitmapFromImageData(*e, crop, options));
  if (auto* e = nativeOf<webapi::Blob>(ctx, source, &kBlobWrapperTypeInfo)) {
    RefPtr<SharedBuffer> data = e->data();
    return settle(canvas2d::createImageBitmapFromBytes(data ? data->span() : ByteSpan(), crop, options));
  }
  if (support::unwrapInterface(ctx, source, &kSVGImageElementWrapperTypeInfo)) {  // no pixels without svg layout and paint
    RefPtr<Promise> p = Promise::create();
    p->rejectWithDOMException(DOMExceptionCode::InvalidStateError, "The source image is not usable.");
    return settle(p);
  }
  es.throwTypeError("The provided value is not of type '(CanvasImageSource or Blob or ImageData)'.");
  return fail();
}

}  // namespace custom
}  // namespace web::bindings
