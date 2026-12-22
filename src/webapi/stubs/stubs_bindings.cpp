// Hand-written JS bindings (js.md section 6 "custom") for the denial stubs: the members the generator cannot bind from
// C++ alone (promise-returning members that take the JS arguments, navigator and screen getters that keep one object
// per document, the callbacks, the Notification and device event constructors). Declared by the generated files as
// web::bindings::custom::*. Owner: webapi-device-stubs. Behaviour: stubs.h and tests/probes/webapi-device-stubs/.
#if CPP_HTML_ENABLE_JS

#include <cmath>
#include <optional>
#include <string>

#include "dom/document.h"
#include "js/binding_support.h"
#include "js/callback.h"
#include "js/exceptions.h"
#include "js/promise_bridge.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/wrapper.h"
#include "webapi/stubs/device_events.h"
#include "webapi/stubs/stubs.h"
#include "webapi/stubs/stubs_js.h"

// --- native callbacks backed by JS functions (WebIDL §3.12 "invoke a callback function") ---------------------------------

namespace web::webapi {

namespace {

// Invokes the callback with one argument made in its realm; nothing happens once that realm is gone.
template <class MakeArgument>
void invokeWithOneArgument(js::CallbackBase& callback, MakeArgument&& makeArgument) {
  js::Realm* realm = callback.callbackRealm();
  if (!realm) return;
  JSContext* ctx = js::context(*realm);
  JSValue argument = makeArgument(*realm, ctx);
  ExceptionState es;
  JSValue result = callback.invoke(JS_UNDEFINED, 1, &argument, nullptr, es);
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, argument);
}

class JsPositionErrorCallback final : public PositionErrorCallback, public js::CallbackBase {
 public:
  JsPositionErrorCallback(js::Realm& realm, JSContext* ctx, JSValueConst function)
      : js::CallbackBase(realm, ctx, function, false) {}
  void call(RefPtr<GeolocationPositionError> error) override {
    invokeWithOneArgument(*this, [&](js::Realm& realm, JSContext*) { return js::toJS(realm, error.get()); });
  }
};

class JsNotificationPermissionCallback final : public NotificationPermissionCallback, public js::CallbackBase {
 public:
  JsNotificationPermissionCallback(js::Realm& realm, JSContext* ctx, JSValueConst function)
      : js::CallbackBase(realm, ctx, function, false) {}
  void call(const String& permission) override {
    invokeWithOneArgument(*this, [&](js::Realm&, JSContext* ctx) { return js::toJS(ctx, permission); });
  }
};

}  // namespace

RefPtr<PositionErrorCallback> makeJSPositionErrorCallback(js::Realm& realm, JSContext* ctx, JSValueConst function) {
  return RefPtr<PositionErrorCallback>(makeRef<JsPositionErrorCallback>(realm, ctx, function));
}

RefPtr<NotificationPermissionCallback> makeJSNotificationPermissionCallback(js::Realm& realm, JSContext* ctx,
                                                                            JSValueConst function) {
  return RefPtr<NotificationPermissionCallback>(makeRef<JsNotificationPermissionCallback>(realm, ctx, function));
}

}  // namespace web::webapi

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

// The brand check for interfaces whose C++ classes belong to other modules (Navigator, Screen, Element, Document).
bool implementsInterface(JSValueConst v, const char* interfaceName) {
  js::WrapperData* data = js::wrapperDataOf(v);
  const js::WrapperTypeInfo* wanted = js::wrapperTypeInfoByName(interfaceName);
  return data && wanted && js::inheritsFrom(data->type, wanted);
}

JSValue throwTypeError(JSContext* ctx, const std::string& message) {
  ExceptionState es;
  es.throwTypeError(String::fromUtf8(message));
  js::throwIfException(ctx, es);
  return JS_EXCEPTION;
}

std::string executePrefix(const char* operation, const char* interfaceName) {
  return std::string("Failed to execute '") + operation + "' on '" + interfaceName + "': ";
}

std::string constructPrefix(const char* interfaceName) {
  return std::string("Failed to construct '") + interfaceName + "': ";
}

JSValue notEnoughArguments(JSContext* ctx, const char* interfaceName, const char* operation, int given) {
  return throwTypeError(ctx, executePrefix(operation, interfaceName) + "1 argument required, but only " +
                                 std::to_string(given) + " present.");
}

// A rejected promise for a JS-side TypeError (WebIDL §3.7.7: a promise-returning operation rejects rather than
// throws, for the brand check and argument conversion too).
JSValue rejectedTypeError(JSContext* ctx, const std::string& message) {
  ExceptionState es;
  es.throwTypeError(String::fromUtf8(message));
  return js::rejectedPromiseFromException(ctx, es);
}

// A rejected promise carrying the exception that is pending on ctx (a throwing getter or conversion).
JSValue rejectedWithPendingException(JSContext* ctx) {
  ExceptionState es;
  js::capturePendingException(ctx, es);
  return js::rejectedPromiseFromException(ctx, es);
}

// --- dictionary members (WebIDL §3.2.17) ---------------------------------------------------------------------------------
// Every reader returns false with an exception pending on ctx. An undefined member leaves `out` at its default.

// A dictionary argument: undefined and null mean all defaults, any other non-object is a TypeError.
bool checkDictionary(JSContext* ctx, JSValueConst v, const std::string& prefix, const char* dictionary) {
  if (JS_IsUndefined(v) || JS_IsNull(v) || JS_IsObject(v)) return true;
  throwTypeError(ctx, prefix + "The provided value is not of type '" + dictionary + "'.");
  return false;
}

// Calls `convert(value)` when `object` is an object with that member.
template <class Convert>
bool readMember(JSContext* ctx, JSValueConst object, const char* name, Convert&& convert) {
  if (!JS_IsObject(object)) return true;
  JSValue value = JS_GetPropertyStr(ctx, object, name);
  if (JS_IsException(value)) return false;
  bool ok = JS_IsUndefined(value) || convert(value);
  JS_FreeValue(ctx, value);
  return ok;
}

bool readBoolean(JSContext* ctx, JSValueConst object, const char* name, bool& out) {
  return readMember(ctx, object, name, [&](JSValueConst v) {
    out = JS_ToBool(ctx, v) == 1;
    return true;
  });
}

bool readString(JSContext* ctx, JSValueConst object, const char* name, String& out) {
  return readMember(ctx, object, name, [&](JSValueConst v) {
    std::optional<String> s = js::toStringValue(ctx, v);
    if (s) out = *s;
    return s.has_value();
  });
}

// A restricted double: NaN and the infinities are a TypeError naming the member and its dictionary.
bool toFiniteDouble(JSContext* ctx, JSValueConst v, const std::string& prefix, const char* dictionary,
                    const char* name, double& out) {
  if (JS_ToFloat64(ctx, &out, v) < 0) return false;
  if (std::isfinite(out)) return true;
  throwTypeError(ctx, prefix + "Failed to read the '" + name + "' property from '" + dictionary +
                          "': The provided double value is non-finite.");
  return false;
}

// `double? name = null`.
bool readNullableDouble(JSContext* ctx, JSValueConst object, const std::string& prefix, const char* dictionary,
                        const char* name, std::optional<double>& out) {
  return readMember(ctx, object, name, [&](JSValueConst v) {
    if (JS_IsNull(v)) return true;
    double d = 0;
    if (!toFiniteDouble(ctx, v, prefix, dictionary, name, d)) return false;
    out = d;
    return true;
  });
}

bool readEventInit(JSContext* ctx, JSValueConst init, dom::EventInit& out) {
  return readBoolean(ctx, init, "bubbles", out.bubbles) && readBoolean(ctx, init, "cancelable", out.cancelable) &&
         readBoolean(ctx, init, "composed", out.composed);
}

// Members in WebIDL order: inherited dictionary first, then lexicographic.
bool readInit(JSContext* ctx, JSValueConst v, const std::string& prefix, DeviceOrientationEvent::Init& out) {
  const char* dictionary = "DeviceOrientationEventInit";
  return checkDictionary(ctx, v, prefix, dictionary) && readEventInit(ctx, v, out) &&
         readBoolean(ctx, v, "absolute", out.absolute) &&
         readNullableDouble(ctx, v, prefix, dictionary, "alpha", out.alpha) &&
         readNullableDouble(ctx, v, prefix, dictionary, "beta", out.beta) &&
         readNullableDouble(ctx, v, prefix, dictionary, "gamma", out.gamma);
}

// The optional nested dictionaries of DeviceMotionEventInit: present (even as null) makes an object, absent stays null.
template <class T>
bool readAxes(JSContext* ctx, JSValueConst init, const std::string& prefix, const char* member, const char* dictionary,
              const char* const (&axes)[3], RefPtr<T>& out) {
  return readMember(ctx, init, member, [&](JSValueConst v) {
    std::string nested = prefix + "Failed to read the '" + member + "' property from 'DeviceMotionEventInit': ";
    if (!checkDictionary(ctx, v, nested, dictionary)) return false;
    std::optional<double> values[3];
    for (int i = 0; i < 3; ++i) {
      if (!readNullableDouble(ctx, v, nested, dictionary, axes[i], values[i])) return false;
    }
    out = makeRef<T>(values[0], values[1], values[2]);
    return true;
  });
}

bool readInit(JSContext* ctx, JSValueConst v, const std::string& prefix, DeviceMotionEvent::Init& out) {
  const char* dictionary = "DeviceMotionEventInit";
  static constexpr const char* kXyz[3] = {"x", "y", "z"};
  static constexpr const char* kAngles[3] = {"alpha", "beta", "gamma"};
  return checkDictionary(ctx, v, prefix, dictionary) && readEventInit(ctx, v, out) &&
         readAxes(ctx, v, prefix, "acceleration", "DeviceMotionEventAccelerationInit", kXyz, out.acceleration) &&
         readAxes(ctx, v, prefix, "accelerationIncludingGravity", "DeviceMotionEventAccelerationInit", kXyz,
                  out.accelerationIncludingGravity) &&
         readMember(ctx, v, "interval",
                    [&](JSValueConst value) {
                      return toFiniteDouble(ctx, value, prefix, dictionary, "interval", out.interval);
                    }) &&
         readAxes(ctx, v, prefix, "rotationRate", "DeviceMotionEventRotationRateInit", kAngles, out.rotationRate);
}

// The members of NotificationOptions that the stub reports back, in lexicographic order.
bool readNotificationOptions(JSContext* ctx, JSValueConst v, NotificationOptions& out) {
  const std::string prefix = constructPrefix("Notification");
  if (!checkDictionary(ctx, v, prefix, "NotificationOptions")) return false;
  return readString(ctx, v, "body", out.body) &&
         readMember(ctx, v, "dir",
                    [&](JSValueConst value) {
                      std::optional<String> dir = js::toStringValue(ctx, value);
                      if (!dir) return false;
                      if (*dir == "auto") out.dir = NotificationDirection::Auto;
                      else if (*dir == "ltr") out.dir = NotificationDirection::Ltr;
                      else if (*dir == "rtl") out.dir = NotificationDirection::Rtl;
                      else {
                        throwTypeError(ctx, prefix +
                                                "Failed to read the 'dir' property from 'NotificationOptions': The "
                                                "provided value '" +
                                                dir->toUtf8() +
                                                "' is not a valid enum value of type NotificationDirection.");
                        return false;
                      }
                      return true;
                    }) &&
         readString(ctx, v, "icon", out.icon) && readString(ctx, v, "lang", out.lang) &&
         readString(ctx, v, "tag", out.tag);
}

// --- one object per document ---------------------------------------------------------------------------------------------

// Navigator and Screen hand out one object per document. The document owns the C++ objects (a supplement, dropped with
// its tree) and the realm roots their wrappers, so handlers and expandos stay ([SameObject]).
struct DocumentStubs : RefCounted<DocumentStubs> {
  RefPtr<Permissions> permissions;
  RefPtr<Geolocation> geolocation;
  RefPtr<Clipboard> clipboard;
  RefPtr<ScreenOrientation> orientation;
};

const char kStubsKey = 0;

// The object in `slot` of the realm's document, made by `create` on first use.
template <class T, class Create>
JSValue documentStub(js::Realm& realm, RefPtr<T> DocumentStubs::*slot, Create&& create) {
  dom::Document* document = realm.executionContext().responsibleDocument();
  if (!document) return JS_UNDEFINED;
  auto* stubs = static_cast<DocumentStubs*>(document->supplement(&kStubsKey));
  if (!stubs) {
    RefPtr<DocumentStubs> made = makeRef<DocumentStubs>();
    stubs = made.get();
    document->setSupplement(&kStubsKey, std::move(made));
  }
  RefPtr<T>& object = stubs->*slot;
  if (!object) {
    object = create();
    realm.addRoot(*object);
  }
  return js::toJS(realm, object.get());
}

// A getter of a partial Navigator or Screen: brand check, then the relevant realm of `this`.
template <class T, class Create>
JSValue documentStubGetter(JSContext* ctx, JSValueConst thisVal, const char* interfaceName,
                           RefPtr<T> DocumentStubs::*slot, Create&& create) {
  js::BindingCallScope scope(ctx);
  if (!implementsInterface(thisVal, interfaceName)) return throwTypeError(ctx, "Illegal invocation");
  js::Realm* realm = js::relevantRealmOf(thisVal);
  if (!realm) return JS_UNDEFINED;
  return documentStub(*realm, slot, [&] { return create(realm->executionContext()); });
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

}  // namespace

// --- Permissions.query (Permissions §5.1) ------------------------------------------------------------------------------

// query(permissionDesc): reads `name` and `userVisibleOnly` from the descriptor like WebIDL dictionary conversion, so
// a throwing getter rejects with its own exception and a missing name rejects with Chrome's TypeError.
JSValue Permissions_query(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  const std::string prefix = executePrefix("query", "Permissions");
  js::Realm* realm = js::realmFor(ctx);
  if (!realm || !tryFrom<Permissions>(ctx, thisVal)) return rejectedTypeError(ctx, prefix + "Illegal invocation");
  if (argc < 1) return rejectedTypeError(ctx, prefix + "1 argument required, but only 0 present.");
  if (!JS_IsObject(argv[0])) return rejectedTypeError(ctx, prefix + "parameter 1 is not of type 'object'.");
  JSValue nameValue = JS_GetPropertyStr(ctx, argv[0], "name");
  if (JS_IsException(nameValue)) return rejectedWithPendingException(ctx);
  if (JS_IsUndefined(nameValue)) {
    return rejectedTypeError(ctx, prefix +
                                      "Failed to read the 'name' property from 'PermissionDescriptor': Required member "
                                      "is undefined.");
  }
  std::optional<String> name = js::toStringValue(ctx, nameValue);
  JS_FreeValue(ctx, nameValue);
  if (!name) return rejectedWithPendingException(ctx);
  bool userVisibleOnly = false;
  if (!readBoolean(ctx, argv[0], "userVisibleOnly", userVisibleOnly)) return rejectedWithPendingException(ctx);
  RefPtr<Promise> promise = Permissions::queryName(*name, userVisibleOnly, realm->executionContext().isSecureContext());
  return js::toJSPromise(*realm, *promise);
}

// --- Geolocation (Geolocation API §5) ----------------------------------------------------------------------------------

namespace {

// getCurrentPosition() and watchPosition(successCallback, optional errorCallback, optional options).
JSValue requestPosition(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, bool watch) {
  js::BindingCallScope scope(ctx);
  const char* operation = watch ? "watchPosition" : "getCurrentPosition";
  Geolocation* geo = tryFrom<Geolocation>(ctx, thisVal);
  if (!geo) return throwTypeError(ctx, "Illegal invocation");
  if (argc < 1) return notEnoughArguments(ctx, "Geolocation", operation, argc);
  const std::string prefix = executePrefix(operation, "Geolocation");
  if (!JS_IsFunction(ctx, argv[0])) return throwTypeError(ctx, prefix + "parameter 1 is not of type 'Function'.");
  JSValueConst onError = argc > 1 ? argv[1] : JS_UNDEFINED;
  bool hasOnError = !JS_IsUndefined(onError) && !JS_IsNull(onError);
  if (hasOnError && !JS_IsFunction(ctx, onError)) {
    return throwTypeError(ctx, prefix + "parameter 2 is not of type 'Function'.");
  }
  if (argc > 2 && !checkDictionary(ctx, argv[2], prefix, "PositionOptions")) return JS_EXCEPTION;
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  RefPtr<PositionErrorCallback> callback;
  if (hasOnError) callback = makeJSPositionErrorCallback(*realm, ctx, onError);
  if (watch) return js::toJS(ctx, static_cast<int32_t>(geo->watchPosition(std::move(callback))));
  geo->getCurrentPosition(std::move(callback));
  return JS_UNDEFINED;
}

}  // namespace

JSValue Geolocation_getCurrentPosition(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return requestPosition(ctx, thisVal, argc, argv, false);
}

JSValue Geolocation_watchPosition(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return requestPosition(ctx, thisVal, argc, argv, true);
}

// --- Notification (Notifications API §4) -------------------------------------------------------------------------------

JSValue Notification_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) {
    return throwTypeError(ctx, constructPrefix("Notification") +
                                   "Please use the 'new' operator, this DOM object constructor cannot be called as a "
                                   "function.");
  }
  js::BindingCallScope scope(ctx);
  if (argc < 1) {
    return throwTypeError(ctx, constructPrefix("Notification") + "1 argument required, but only 0 present.");
  }
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  ExceptionState es;
  String title = js::toDOMString(ctx, argv[0], es);
  if (es.hadException()) return js::throwException(ctx, es);
  NotificationOptions options;
  if (argc > 1 && !readNotificationOptions(ctx, argv[1], options)) return JS_EXCEPTION;
  RefPtr<Notification> notification = Notification::create(realm->executionContext(), title, std::move(options));
  return wrapWithNewTarget(ctx, *realm, newTarget, *notification);
}

// Notification.requestPermission(optional deprecatedCallback).
JSValue Notification_requestPermission(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  RefPtr<NotificationPermissionCallback> callback;
  if (argc > 0 && !JS_IsUndefined(argv[0])) {
    if (!JS_IsFunction(ctx, argv[0])) {
      return rejectedTypeError(ctx, executePrefix("requestPermission", "Notification") +
                                        "parameter 1 is not of type 'Function'.");
    }
    callback = makeJSNotificationPermissionCallback(*realm, ctx, argv[0]);
  }
  RefPtr<Promise> promise = Notification::requestPermission(&realm->executionContext(), std::move(callback));
  return js::toJSPromise(*realm, *promise);
}

// --- Clipboard (Clipboard API §5) --------------------------------------------------------------------------------------

JSValue Clipboard_read(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  Clipboard* clipboard = tryFrom<Clipboard>(ctx, thisVal);
  js::Realm* realm = js::realmFor(ctx);
  if (!clipboard || !realm) return rejectedTypeError(ctx, executePrefix("read", "Clipboard") + "Illegal invocation");
  return js::toJSPromise(*realm, *clipboard->read());
}

// write(data): data is a sequence<ClipboardItem>. An empty one resolves; a non-empty one rejects, because
// ClipboardItem is not implemented.
JSValue Clipboard_write(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  const std::string prefix = executePrefix("write", "Clipboard");
  Clipboard* clipboard = tryFrom<Clipboard>(ctx, thisVal);
  js::Realm* realm = js::realmFor(ctx);
  if (!clipboard || !realm) return rejectedTypeError(ctx, prefix + "Illegal invocation");
  if (argc < 1) return rejectedTypeError(ctx, prefix + "1 argument required, but only 0 present.");
  if (!JS_IsObject(argv[0])) {
    return rejectedTypeError(ctx, prefix + "The provided value cannot be converted to a sequence.");
  }
  // The first item settles the answer, so iteration stops there (an endless iterable included).
  bool hasItems = false;
  ExceptionState es;
  bool completed = js::iterate(
      ctx, argv[0],
      [](JSContext*, JSValueConst, void* found) {
        *static_cast<bool*>(found) = true;
        return false;
      },
      &hasItems, es);
  if (!completed && !hasItems) return js::rejectedPromiseFromException(ctx, es);
  return js::toJSPromise(*realm, *clipboard->write(hasItems));
}

JSValue Navigator_get_clipboard(JSContext* ctx, JSValueConst thisVal) {
  js::Realm* realm = js::relevantRealmOf(thisVal);
  // [SecureContext]: no clipboard in an insecure page.
  if (realm && implementsInterface(thisVal, "Navigator") && !realm->executionContext().isSecureContext()) {
    return JS_UNDEFINED;
  }
  return documentStubGetter(ctx, thisVal, "Navigator", &DocumentStubs::clipboard,
                            [](dom::ExecutionContext&) { return Clipboard::create(); });
}

// --- ScreenOrientation (Screen Orientation §4) and Screen.orientation ----------------------------------------------------

JSValue ScreenOrientation_lock(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  const std::string prefix = executePrefix("lock", "ScreenOrientation");
  ScreenOrientation* orientation = tryFrom<ScreenOrientation>(ctx, thisVal);
  js::Realm* realm = js::realmFor(ctx);
  if (!orientation || !realm) return rejectedTypeError(ctx, prefix + "Illegal invocation");
  if (argc < 1) return rejectedTypeError(ctx, prefix + "1 argument required, but only 0 present.");
  ExceptionState es;
  String type = js::toUSVString(ctx, argv[0], es);
  if (es.hadException()) return js::rejectedPromiseFromException(ctx, es);
  return js::toJSPromise(*realm, *orientation->lock(type));
}

JSValue Screen_get_orientation(JSContext* ctx, JSValueConst thisVal) {
  return documentStubGetter(ctx, thisVal, "Screen", &DocumentStubs::orientation,
                            [](dom::ExecutionContext&) { return ScreenOrientation::create(); });
}

// --- Navigator: permissions, geolocation, vibrate (Permissions §5, Geolocation §4, Vibration §4) -------------------------

JSValue Navigator_get_permissions(JSContext* ctx, JSValueConst thisVal) {
  return documentStubGetter(ctx, thisVal, "Navigator", &DocumentStubs::permissions,
                            [](dom::ExecutionContext& context) { return Permissions::create(context); });
}

JSValue Navigator_get_geolocation(JSContext* ctx, JSValueConst thisVal) {
  return documentStubGetter(ctx, thisVal, "Navigator", &DocumentStubs::geolocation,
                            [](dom::ExecutionContext& context) { return Geolocation::create(context); });
}

JSValue Navigator_vibrate(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  if (!implementsInterface(thisVal, "Navigator")) return throwTypeError(ctx, "Illegal invocation");
  if (argc < 1) return notEnoughArguments(ctx, "Navigator", "vibrate", argc);
  return JS_NewBool(ctx, vibrate());
}

// --- Element, Document: fullscreen and pointer lock ---------------------------------------------------------------------

namespace {

JSValue rejectedRequest(JSContext* ctx, JSValueConst thisVal, const char* operation, const char* interfaceName,
                        RefPtr<Promise> (*request)()) {
  js::BindingCallScope scope(ctx);
  js::Realm* realm = js::realmFor(ctx);
  if (!realm || !implementsInterface(thisVal, interfaceName)) {
    return rejectedTypeError(ctx, executePrefix(operation, interfaceName) + "Illegal invocation");
  }
  return js::toJSPromise(*realm, *request());
}

}  // namespace

JSValue Element_requestFullscreen(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  return rejectedRequest(ctx, thisVal, "requestFullscreen", "Element", rejectFullscreenRequest);
}

JSValue Element_requestPointerLock(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  return rejectedRequest(ctx, thisVal, "requestPointerLock", "Element", rejectPointerLockRequest);
}

JSValue Document_exitFullscreen(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  return rejectedRequest(ctx, thisVal, "exitFullscreen", "Document", rejectExitFullscreenRequest);
}

namespace {

// A getter of the Document partial: brand check, then the document behind `this`.
template <class Get>
JSValue documentGetter(JSContext* ctx, JSValueConst thisVal, Get&& get) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  dom::Node* node = implementsInterface(thisVal, "Document") ? js::fromJS<dom::Node>(ctx, thisVal, es) : nullptr;
  if (!node) return throwTypeError(ctx, "Illegal invocation");
  return get(static_cast<dom::Document&>(*node));
}

}  // namespace

// Fullscreen §4: enabled in a document that has a browsing context (Chrome 159); no document is ever fullscreen.
JSValue Document_get_fullscreenEnabled(JSContext* ctx, JSValueConst thisVal) {
  return documentGetter(ctx, thisVal, [&](dom::Document& document) { return JS_NewBool(ctx, document.host() != nullptr); });
}

JSValue Document_get_fullscreen(JSContext* ctx, JSValueConst thisVal) {
  return documentGetter(ctx, thisVal, [&](dom::Document&) { return JS_NewBool(ctx, false); });
}

// Pointer Lock §3.2 exitPointerLock(): nothing is locked.
JSValue Document_exitPointerLock(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  return documentGetter(ctx, thisVal, [](dom::Document&) { return JS_UNDEFINED; });
}

// --- DeviceOrientationEvent and DeviceMotionEvent constructors (Device Orientation §4.1, §4.2) ----------------------------

namespace {

template <class E>
JSValue constructEvent(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv, const char* name) {
  const std::string prefix = constructPrefix(name);
  if (JS_IsUndefined(newTarget)) {
    return throwTypeError(ctx, prefix + "Please use the 'new' operator, this DOM object constructor cannot be called "
                                        "as a function.");
  }
  js::BindingCallScope scope(ctx);
  if (argc < 1) return throwTypeError(ctx, prefix + "1 argument required, but only 0 present.");
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  ExceptionState es;
  String type = js::toDOMString(ctx, argv[0], es);
  if (es.hadException()) return js::throwException(ctx, es);
  typename E::Init init;
  if (argc > 1 && !readInit(ctx, argv[1], prefix, init)) return JS_EXCEPTION;
  RefPtr<E> event = makeRef<E>(AtomicString(type), init);
  event->setTrusted(false);  // DOM §2.5: an event made by a constructor is not trusted
  return wrapWithNewTarget(ctx, *realm, newTarget, *event);
}

}  // namespace

JSValue DeviceOrientationEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return constructEvent<DeviceOrientationEvent>(ctx, newTarget, argc, argv, "DeviceOrientationEvent");
}

JSValue DeviceMotionEvent_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  return constructEvent<DeviceMotionEvent>(ctx, newTarget, argc, argv, "DeviceMotionEvent");
}

}  // namespace web::bindings::custom

#endif  // CPP_HTML_ENABLE_JS
