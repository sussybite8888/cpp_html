// Hand-written JS bindings (js.md section 6 "custom") for the denial stubs: the members the generator cannot bind from
// C++ alone (promise-returning members that take the JS arguments, navigator and screen getters that keep one object
// per document, the Geolocation callbacks and the Notification constructor). Declared by the generated files as
// web::bindings::custom::*. Owner: webapi-device-stubs. Behaviour: stubs.h.
#if CPP_HTML_ENABLE_JS

#include <map>
#include <optional>
#include <string>

#include "dom/execution_context.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/promise_bridge.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/wrapper.h"
#include "webapi/stubs/device_events.h"
#include "webapi/stubs/stubs.h"

namespace web::bindings::custom {

namespace {

using namespace web::webapi;

const js::WrapperTypeInfo& infoOf(const WrapperTypeKey& key) { return *static_cast<const js::WrapperTypeInfo*>(key.info); }

// The native object when `v` is a wrapper of T (or a subtype); null otherwise (no exception recorded).
template <class T>
T* tryFrom(JSContext* ctx, JSValueConst v) {
  if (!JS_IsObject(v)) return nullptr;
  ExceptionState scratch;
  return js::fromJS<T>(ctx, v, scratch);
}

JSValue throwTypeError(JSContext* ctx, const std::string& message) {
  ExceptionState es;
  es.throwTypeError(String::fromUtf8(message));
  js::throwIfException(ctx, es);
  return JS_EXCEPTION;
}

JSValue notEnoughArguments(JSContext* ctx, const char* interfaceName, const char* operation, int given) {
  return throwTypeError(ctx, std::string("Failed to execute '") + operation + "' on '" + interfaceName +
                                 "': 1 argument required, but only " + std::to_string(given) + " present.");
}

// A rejected promise for a JS-side TypeError (WebIDL §3.2: argument conversion failures of a promise-returning
// operation reject rather than throw).
JSValue rejectedTypeError(JSContext* ctx, const std::string& message) {
  ExceptionState es;
  es.throwTypeError(String::fromUtf8(message));
  return js::rejectedPromiseFromException(ctx, es);
}

// A rejected promise carrying the exception that is pending on ctx (a throwing getter or conversion).
JSValue rejectedWithPendingException(JSContext* ctx) {
  JSValue reason = JS_GetException(ctx);
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    JS_FreeValue(ctx, reason);
    return promise;
  }
  JSValue ret = JS_Call(ctx, funcs[1], JS_UNDEFINED, 1, &reason);
  JS_FreeValue(ctx, ret);
  JS_FreeValue(ctx, reason);
  JS_FreeValue(ctx, funcs[0]);
  JS_FreeValue(ctx, funcs[1]);
  return promise;
}

// Navigator, Screen and friends hand out one object per document (the same object on every access).
struct DocumentStubs {
  RefPtr<Permissions> permissions;
  RefPtr<Geolocation> geolocation;
  RefPtr<Clipboard> clipboard;
  RefPtr<ScreenOrientation> orientation;
};

DocumentStubs& stubsFor(dom::ExecutionContext& context) {
  static auto* byContext = new std::map<const dom::ExecutionContext*, DocumentStubs>();
  return (*byContext)[&context];
}

// Wraps `object` with the prototype of newTarget (GetPrototypeFromConstructor), as the generated constructors do.
template <class T>
JSValue wrapWithNewTarget(JSContext* ctx, js::Realm& realm, JSValueConst newTarget, T& object) {
  JSValue proto = JS_GetPropertyStr(ctx, newTarget, "prototype");
  if (JS_IsException(proto)) return proto;
  if (!JS_IsObject(proto)) {
    JS_FreeValue(ctx, proto);
    proto = js::prototypeFor(realm, infoOf(T::kWrapperTypeKey));
  }
  JSValue wrapper = js::toJSWithPrototype(realm, object, proto);
  JS_FreeValue(ctx, proto);
  return wrapper;
}

// A PositionErrorCallback that calls a JS function with a GeolocationPositionError on the task that delivers it.
// The function is owned by the adapter and released after the call, or by the destructor when the task never ran (a
// dropped task or a closed document). A destroyed realm is detected with realmFor and its function is not touched.
class JsPositionErrorCallback final : public PositionErrorCallback {
 public:
  JsPositionErrorCallback(JSContext* ctx, js::Realm& realm, JSValue fn) : ctx_(ctx), realm_(&realm), fn_(fn) {}
  ~JsPositionErrorCallback() override {
    if (!JS_IsUndefined(fn_) && js::realmFor(ctx_) == realm_) JS_FreeValue(ctx_, fn_);
  }
  void call(RefPtr<GeolocationPositionError> error) override {
    if (JS_IsUndefined(fn_) || js::realmFor(ctx_) != realm_) return;
    js::BindingCallScope scope(ctx_);
    JSValue arg = js::toJS(*realm_, error.get());
    JSValue ret = JS_Call(ctx_, fn_, JS_UNDEFINED, 1, &arg);
    if (JS_IsException(ret)) JS_FreeValue(ctx_, JS_GetException(ctx_));
    JS_FreeValue(ctx_, ret);
    JS_FreeValue(ctx_, arg);
    JS_FreeValue(ctx_, fn_);
    fn_ = JS_UNDEFINED;
  }

 private:
  JSContext* ctx_;
  js::Realm* realm_;
  JSValue fn_;
};

// The optional errorCallback argument: undefined and null mean none; anything else must be callable.
RefPtr<PositionErrorCallback> errorCallbackFrom(JSContext* ctx, js::Realm& realm, JSValueConst v, bool& ok) {
  ok = true;
  if (JS_IsUndefined(v) || JS_IsNull(v)) return nullptr;
  if (!JS_IsFunction(ctx, v)) {
    ok = false;
    return nullptr;
  }
  return RefPtr<PositionErrorCallback>(makeRef<JsPositionErrorCallback>(ctx, realm, JS_DupValue(ctx, v)));
}

}  // namespace

// --- Permissions.query (Permissions §5.1) ------------------------------------------------------------------------------

// query(permissionDesc): reads `name` and `userVisibleOnly` from the descriptor like WebIDL dictionary conversion, so
// a throwing getter rejects with its own exception and a missing name rejects with Chrome's TypeError.
JSValue Permissions_query(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  const std::string prefix = "Failed to execute 'query' on 'Permissions': ";
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_ThrowTypeError(ctx, "no realm");
  if (argc < 1) return rejectedTypeError(ctx, prefix + "1 argument required, but only 0 present.");
  if (!JS_IsObject(argv[0])) return rejectedTypeError(ctx, prefix + "parameter 1 is not of type 'object'.");
  JSValue nameValue = JS_GetPropertyStr(ctx, argv[0], "name");
  if (JS_IsException(nameValue)) return rejectedWithPendingException(ctx);
  if (JS_IsUndefined(nameValue)) {
    JS_FreeValue(ctx, nameValue);
    return rejectedTypeError(ctx, prefix +
                                      "Failed to read the 'name' property from 'PermissionDescriptor': Required member "
                                      "is undefined.");
  }
  std::optional<String> name = js::toStringValue(ctx, nameValue);
  JS_FreeValue(ctx, nameValue);
  if (!name) return rejectedWithPendingException(ctx);
  JSValue visibleValue = JS_GetPropertyStr(ctx, argv[0], "userVisibleOnly");
  if (JS_IsException(visibleValue)) return rejectedWithPendingException(ctx);
  bool userVisibleOnly = JS_ToBool(ctx, visibleValue) == 1;
  JS_FreeValue(ctx, visibleValue);
  RefPtr<Promise> promise = Permissions::queryName(*name, userVisibleOnly, realm->executionContext().isSecureContext());
  return js::toJSPromise(*realm, *promise);
}

// --- Geolocation (Geolocation API §5) ----------------------------------------------------------------------------------

JSValue Geolocation_getCurrentPosition(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  Geolocation* geo = tryFrom<Geolocation>(ctx, thisVal);
  if (!geo) return throwTypeError(ctx, "Illegal invocation");
  if (argc < 1) return notEnoughArguments(ctx, "Geolocation", "getCurrentPosition", argc);
  if (!JS_IsFunction(ctx, argv[0])) {
    return throwTypeError(ctx, "Failed to execute 'getCurrentPosition' on 'Geolocation': parameter 1 is not of type "
                               "'PositionCallback'.");
  }
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  bool ok = true;
  RefPtr<PositionErrorCallback> onError = errorCallbackFrom(ctx, *realm, argc > 1 ? argv[1] : JS_UNDEFINED, ok);
  if (!ok) {
    return throwTypeError(ctx, "Failed to execute 'getCurrentPosition' on 'Geolocation': parameter 2 is not of type "
                               "'PositionErrorCallback'.");
  }
  geo->getCurrentPosition(std::move(onError));
  return JS_UNDEFINED;
}

JSValue Geolocation_watchPosition(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  Geolocation* geo = tryFrom<Geolocation>(ctx, thisVal);
  if (!geo) return throwTypeError(ctx, "Illegal invocation");
  if (argc < 1) return notEnoughArguments(ctx, "Geolocation", "watchPosition", argc);
  if (!JS_IsFunction(ctx, argv[0])) {
    return throwTypeError(ctx, "Failed to execute 'watchPosition' on 'Geolocation': parameter 1 is not of type "
                               "'PositionCallback'.");
  }
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  bool ok = true;
  RefPtr<PositionErrorCallback> onError = errorCallbackFrom(ctx, *realm, argc > 1 ? argv[1] : JS_UNDEFINED, ok);
  if (!ok) {
    return throwTypeError(ctx, "Failed to execute 'watchPosition' on 'Geolocation': parameter 2 is not of type "
                               "'PositionErrorCallback'.");
  }
  return js::toJS(ctx, static_cast<int32_t>(geo->watchPosition(std::move(onError))));
}

// --- Notification (Notifications API §4) -------------------------------------------------------------------------------

// new Notification(title, options): the options are accepted and ignored (nothing is shown).
JSValue Notification_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) {
    return JS_ThrowTypeError(ctx, "Failed to construct 'Notification': Please use the 'new' operator, this DOM object "
                                  "constructor cannot be called as a function.");
  }
  js::BindingCallScope scope(ctx);
  if (argc < 1) return throwTypeError(ctx, "Failed to construct 'Notification': 1 argument required, but only 0 present.");
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  ExceptionState es;
  String title = js::toUSVString(ctx, argv[0], es);
  if (es.hadException()) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  RefPtr<Notification> notification = Notification::create(realm->executionContext(), title);
  return wrapWithNewTarget(ctx, *realm, newTarget, *notification);
}

// Notification.requestPermission(deprecatedCallback): resolves "denied"; the deprecated callback is never invoked.
JSValue Notification_requestPermission(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  return js::toJSPromise(*realm, *Notification::requestPermission());
}

// --- Clipboard (Clipboard API §5) --------------------------------------------------------------------------------------

JSValue Clipboard_read(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  Clipboard* clipboard = tryFrom<Clipboard>(ctx, thisVal);
  js::Realm* realm = js::realmFor(ctx);
  if (!clipboard || !realm) return throwTypeError(ctx, "Illegal invocation");
  return js::toJSPromise(*realm, *clipboard->read());
}

// write(data): an empty item list resolves; a non-empty one rejects, because ClipboardItem is not implemented.
JSValue Clipboard_write(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  Clipboard* clipboard = tryFrom<Clipboard>(ctx, thisVal);
  js::Realm* realm = js::realmFor(ctx);
  if (!clipboard || !realm) return throwTypeError(ctx, "Illegal invocation");
  if (argc < 1) return rejectedTypeError(ctx, "Failed to execute 'write' on 'Clipboard': 1 argument required, but only 0 present.");
  bool hasItems = true;
  if (JS_IsArray(argv[0])) {
    JSValue length = JS_GetPropertyStr(ctx, argv[0], "length");
    int64_t count = 0;
    if (!JS_IsException(length)) JS_ToInt64(ctx, &count, length);
    JS_FreeValue(ctx, length);
    hasItems = count != 0;
  }
  return js::toJSPromise(*realm, *clipboard->write(hasItems));
}

JSValue Navigator_get_clipboard(JSContext* ctx, JSValueConst) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  dom::ExecutionContext& context = realm->executionContext();
  if (!context.isSecureContext()) return JS_UNDEFINED;  // [SecureContext]: no clipboard in an insecure page
  DocumentStubs& stubs = stubsFor(context);
  if (!stubs.clipboard) stubs.clipboard = Clipboard::create();
  return js::toJS(*realm, stubs.clipboard.get());
}

// --- ScreenOrientation (Screen Orientation §4) and Screen.orientation ----------------------------------------------------

JSValue ScreenOrientation_lock(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ScreenOrientation* orientation = tryFrom<ScreenOrientation>(ctx, thisVal);
  js::Realm* realm = js::realmFor(ctx);
  if (!orientation || !realm) return throwTypeError(ctx, "Illegal invocation");
  if (argc < 1) return rejectedTypeError(ctx, "Failed to execute 'lock' on 'ScreenOrientation': 1 argument required, but only 0 present.");
  ExceptionState es;
  String type = js::toUSVString(ctx, argv[0], es);
  if (es.hadException()) return js::rejectedPromiseFromException(ctx, es);
  return js::toJSPromise(*realm, *orientation->lock(type));
}

JSValue Screen_get_orientation(JSContext* ctx, JSValueConst) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  DocumentStubs& stubs = stubsFor(realm->executionContext());
  if (!stubs.orientation) stubs.orientation = ScreenOrientation::create();
  return js::toJS(*realm, stubs.orientation.get());
}

// --- Navigator: permissions, geolocation, vibrate (Permissions §5, Geolocation §4, Vibration §4) -------------------------

JSValue Navigator_get_permissions(JSContext* ctx, JSValueConst) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  DocumentStubs& stubs = stubsFor(realm->executionContext());
  if (!stubs.permissions) stubs.permissions = Permissions::create(realm->executionContext());
  return js::toJS(*realm, stubs.permissions.get());
}

JSValue Navigator_get_geolocation(JSContext* ctx, JSValueConst) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  DocumentStubs& stubs = stubsFor(realm->executionContext());
  if (!stubs.geolocation) stubs.geolocation = Geolocation::create(realm->executionContext());
  return js::toJS(*realm, stubs.geolocation.get());
}

JSValue Navigator_vibrate(JSContext* ctx, JSValueConst, int argc, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  if (argc < 1) return notEnoughArguments(ctx, "Navigator", "vibrate", argc);
  return JS_NewBool(ctx, vibrate());
}

// --- Element, Document and DocumentOrShadowRoot: fullscreen and pointer lock --------------------------------------------

JSValue Element_requestFullscreen(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  return js::toJSPromise(*realm, *rejectFullscreenRequest());
}

JSValue Element_requestPointerLock(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  return js::toJSPromise(*realm, *rejectPointerLockRequest());
}

JSValue Document_exitFullscreen(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  return js::toJSPromise(*realm, *rejectExitFullscreenRequest());
}

// --- DeviceOrientationEvent and DeviceMotionEvent constructors (Device Orientation §4.1, §4.2) ----------------------------

// new DeviceOrientationEvent(type, init): the type is taken; the init members are not read (the event reports null
// sensor members either way). Chrome reads the init dictionary, which is a known gap of this stub.
template <class E>
JSValue constructEvent(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv, const char* name) {
  if (JS_IsUndefined(newTarget)) {
    std::string message = std::string("Failed to construct '") + name +
                          "': Please use the 'new' operator, this DOM object constructor cannot be called as a function.";
    return JS_ThrowTypeError(ctx, "%s", message.c_str());
  }
  js::BindingCallScope scope(ctx);
  if (argc < 1) {
    return throwTypeError(ctx, std::string("Failed to construct '") + name + "': 1 argument required, but only 0 present.");
  }
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  ExceptionState es;
  String type = js::toUSVString(ctx, argv[0], es);
  if (es.hadException()) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  RefPtr<E> event = makeRef<E>(AtomicString(type));
  return wrapWithNewTarget(ctx, *realm, newTarget, *event);
}

JSValue DeviceOrientationEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return constructEvent<DeviceOrientationEvent>(ctx, newTarget, argc, argv, "DeviceOrientationEvent");
}

JSValue DeviceMotionEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return constructEvent<DeviceMotionEvent>(ctx, newTarget, argc, argv, "DeviceMotionEvent");
}

}  // namespace web::bindings::custom

#endif  // CPP_HTML_ENABLE_JS
