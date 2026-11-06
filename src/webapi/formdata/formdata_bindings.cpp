// Hand-written binding of the FormData constructor (XHR §4.3): `constructor(optional HTMLFormElement form,
// optional HTMLElement? submitter = null)`. The generator's conversion of an optional interface argument without a
// default does not compile (it assigns a RefPtr to a support::Ptr), so the arguments are unwrapped here.
// Declared by the generated FormData.cpp as web::bindings::custom::FormData_constructor.
// Owner: webapi-url-encoding-file.
#if CPP_HTML_ENABLE_JS

#include "dom/execution_context.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#include "webapi/formdata/form_data.h"

namespace web::bindings::custom {

namespace {
const js::WrapperTypeInfo* infoOf(const WrapperTypeKey& key) { return static_cast<const js::WrapperTypeInfo*>(key.info); }
}  // namespace

JSValue FormData_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget))
    return JS_ThrowTypeError(ctx, "Failed to construct 'FormData': Please use the 'new' operator, this DOM object constructor cannot be called as a function.");
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  js::Realm* realm = js::realmFor(ctx);
  html::HTMLFormElement* form = nullptr;
  html::HTMLElement* submitter = nullptr;
  if (argc > 0 && !JS_IsUndefined(argv[0])) {
    auto* object = JS_IsObject(argv[0]) ? js::thisObject(ctx, argv[0], infoOf(html::HTMLFormElement::kWrapperTypeKey), es) : nullptr;
    form = static_cast<html::HTMLFormElement*>(object);
    if (!form) {
      es.clear();
      es.throwTypeError(String("Failed to construct 'FormData': parameter 1 is not of type 'HTMLFormElement'."));
    }
  }
  if (!es.hadException() && argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
    auto* object = JS_IsObject(argv[1]) ? js::thisObject(ctx, argv[1], infoOf(html::HTMLElement::kWrapperTypeKey), es) : nullptr;
    submitter = static_cast<html::HTMLElement*>(object);
    if (!submitter) {
      es.clear();
      es.throwTypeError(String("Failed to construct 'FormData': parameter 2 is not of type 'HTMLElement'."));
    }
  }
  RefPtr<webapi::FormData> data;
  if (!es.hadException() && realm) data = webapi::FormData::create(realm->executionContext(), form, submitter, es);
  if (es.hadException() || !data) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  // GetPrototypeFromConstructor(newTarget, %FormData.prototype%).
  JSValue proto = JS_GetPropertyStr(ctx, newTarget, "prototype");
  if (JS_IsException(proto)) return proto;
  if (!JS_IsObject(proto)) {
    JS_FreeValue(ctx, proto);
    proto = js::prototypeFor(*realm, *infoOf(webapi::FormData::kWrapperTypeKey));
  }
  JSValue wrapper = js::toJSWithPrototype(*realm, *data, proto);
  JS_FreeValue(ctx, proto);
  return wrapper;
}

}  // namespace web::bindings::custom

#endif  // CPP_HTML_ENABLE_JS
