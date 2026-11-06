// Cross-origin WindowProxy results for frame-reaching getters. Owner: browser-navigation.
#include "browser/navigation/cross_origin_access.h"

#if CPP_HTML_ENABLE_JS

#include "browser/frame.h"
#include "browser/navigation/navigation_policy.h"
#include "dom/document.h"
#include "js/cross_origin.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"

namespace web::browser {

namespace {

// `value` (owned) is what the original getter returned: a Window's global, seen from the getter's realm as itself or as a cross-origin
// proxy. That realm stands for the script: only script same-origin with an element or an event can hold it at all. (The entry realm
// would not do: a promise job of a retired frame is the entry realm of whatever it calls.)
JSValue filterWindow(JSContext* ctx, JSValue value) {
  if (!JS_IsObject(value)) return value;
  js::Runtime* runtime = js::runtimeFor(ctx);
  js::Realm* target = runtime ? runtime->realmForGlobal(JS_VALUE_GET_PTR(value)) : nullptr;
  js::Realm* accessing = js::realmFor(ctx);
  if (!target || !accessing || target == accessing) return value;
  Frame* from = frameOfDocument(accessing->document());
  Frame* to = frameOfDocument(target->document());
  if (from && to && from->isSameOrigin(*to)) return value;
  JS_FreeValue(ctx, value);
  return js::CrossOriginWindowProxy::create(*accessing, *target);
}

JSValue filteredGetter(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*, int, JSValue* data) {
  JSValue result = JS_Call(ctx, data[0], thisVal, 0, nullptr);
  if (JS_IsException(result)) return result;
  return filterWindow(ctx, result);
}

void wrapGetter(js::Realm& realm, const char* interfaceName, const char* property) {
  const js::WrapperTypeInfo* type = js::wrapperTypeInfoByName(interfaceName);
  if (!type) return;
  JSContext* ctx = js::context(realm);
  JSValue prototype = js::prototypeFor(realm, *type);
  JSAtom atom = JS_NewAtom(ctx, property);
  JSPropertyDescriptor desc;
  if (JS_IsObject(prototype) && JS_GetOwnProperty(ctx, &desc, prototype, atom) > 0) {
    if ((desc.flags & JS_PROP_GETSET) && JS_IsFunction(ctx, desc.getter)) {
      JSValue getter = JS_NewCFunctionData(ctx, &filteredGetter, 0, 0, 1, &desc.getter);
      JS_DefinePropertyValueStr(ctx, getter, "name", JS_NewString(ctx, (std::string("get ") + property).c_str()), JS_PROP_CONFIGURABLE);
      JS_DefineProperty(ctx, prototype, atom, JS_UNDEFINED, getter, JS_UNDEFINED, JS_PROP_HAS_GET);
      JS_FreeValue(ctx, getter);
    }
    JS_FreeValue(ctx, desc.getter);
    JS_FreeValue(ctx, desc.setter);
    JS_FreeValue(ctx, desc.value);
  }
  JS_FreeAtom(ctx, atom);
  JS_FreeValue(ctx, prototype);
}

}  // namespace

void installCrossOriginAccess(js::Realm& realm) {
  if (!realm.isAlive()) return;
  wrapGetter(realm, "HTMLIFrameElement", "contentWindow");
  wrapGetter(realm, "HTMLFrameElement", "contentWindow");
  wrapGetter(realm, "HTMLObjectElement", "contentWindow");
  wrapGetter(realm, "MessageEvent", "source");
}

}  // namespace web::browser

#else

namespace web::browser {
void installCrossOriginAccess(js::Realm&) {}
}  // namespace web::browser

#endif
