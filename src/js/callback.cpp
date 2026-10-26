// JS-backed callbacks, event listeners and event handlers (docs/design/js.md
// §5, WebIDL §3.11-§3.12, HTML §8.1.8.1). Owner after wave 0: js-runtime-gc
// (CallbackBase, JSEventListener) and js-script-execution (JSEventHandler).
#if CPP_HTML_ENABLE_JS

#include "js/callback.h"

#include <cstring>
#include <optional>

#include "dom/event.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/events/ui_events.h"
#include "js/exceptions.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/wrapper.h"

namespace web::js {

CallbackBase::CallbackBase(Realm& realm, JSContext* ctx, JSValueConst callable, bool isCallbackInterface)
    : realm_(&realm), runtime_(&realm.runtime()), isCallbackInterface_(isCallbackInterface) {
  setSlot(callable_, ctx, callable);
}

CallbackBase::~CallbackBase() = default;

Realm* CallbackBase::callbackRealm() const {
  if (!Runtime::isLive(runtime_) || !runtime_->isRealmAlive(realm_) || !realm_->isAlive()) return nullptr;
  return realm_;
}

bool CallbackBase::sameCallback(const CallbackBase& other) const {
  if (callable_.isEmpty() || other.callable_.isEmpty()) return false;
  return JS_VALUE_GET_TAG(raw(callable_)) == JS_TAG_OBJECT && JS_VALUE_GET_TAG(raw(other.callable_)) == JS_TAG_OBJECT &&
         JS_VALUE_GET_PTR(raw(callable_)) == JS_VALUE_GET_PTR(raw(other.callable_));
}

JSValue CallbackBase::invoke(JSValueConst thisArg, int argc, JSValueConst* argv, const char* methodName,
                             ExceptionState& es, OnException mode) {
  Realm* realm = callbackRealm();
  if (!realm || callable_.isEmpty()) return JS_UNDEFINED;
  JSContext* ctx = context(*realm);
  applyPendingRehoming(*runtime_);  // a safe point (ARCHITECTURE.md §6.3)
  // "Prepare to run script" with the callback's realm (HTML §8.1.4.4); the
  // scope's destructor runs "clean up after running script".
  Realm::Scope scope(*realm);
  JSValue object = dupSlot(ctx, callable_);
  JSValue function = JS_DupValue(ctx, object);
  JSValue self = JS_DupValue(ctx, thisArg);
  // WebIDL §3.11 steps 9-10: a callback interface object that is not callable
  // provides the operation as a property, called with `this` = the object.
  if (isCallbackInterface_ && !JS_IsFunction(ctx, object)) {
    JS_FreeValue(ctx, function);
    function = JS_GetPropertyStr(ctx, object, methodName ? methodName : "handleEvent");
    if (!JS_IsException(function) && !JS_IsFunction(ctx, function)) {
      JS_FreeValue(ctx, function);
      function = JS_ThrowTypeError(ctx, "The provided callback is not callable (no '%s' method).",
                                   methodName ? methodName : "handleEvent");
    }
    JS_FreeValue(ctx, self);
    self = JS_DupValue(ctx, object);
  }
  JSValue result = JS_IsException(function) ? JS_EXCEPTION : JS_Call(ctx, function, self, argc, argv);
  JS_FreeValue(ctx, function);
  JS_FreeValue(ctx, self);
  JS_FreeValue(ctx, object);
  if (JS_IsException(result)) {
    if (mode == OnException::Rethrow)
      es.rethrowJSException();
    else
      reportPendingException(ctx);  // HTML §8.1.4.6 "report the exception"
  }
  return result;
}

// --- JSEventListener (DOM §2.10 "inner invoke", WebIDL §3.11 call a user object's operation) ---

RefPtr<JSEventListener> JSEventListener::create(Realm& realm, JSContext* ctx, JSValueConst listener) {
  if (!JS_IsObject(listener)) return nullptr;
  return adoptRef(new JSEventListener(realm, ctx, listener, !JS_IsFunction(ctx, listener)));
}

void JSEventListener::handleEvent(dom::EventTarget& currentTarget, dom::Event& event) {
  Realm* realm = callbackRealm();
  if (!realm) return;
  JSContext* ctx = context(*realm);
  JSValue target = toJS(*realm, &currentTarget);
  JSValue arg = toJS(*realm, &event);
  ExceptionState es;
  JSValue result = invoke(target, 1, &arg, "handleEvent", es);
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, arg);
  JS_FreeValue(ctx, target);
}

bool JSEventListener::matches(const dom::EventListener& other) const {
  if (this == &other) return true;
  const auto* js = dynamic_cast<const JSEventListener*>(&other);  // add/removeEventListener only
  return js && !isAttributeHandler() && !js->isAttributeHandler() && sameCallback(*js);
}

// --- JSEventHandler (HTML §8.1.8.1 "the event handler processing algorithm") ---------

RefPtr<JSEventHandler> JSEventHandler::create(Realm& realm, JSContext* ctx, JSValueConst function, Kind kind) {
  if (!JS_IsObject(function)) return nullptr;
  return adoptRef(new JSEventHandler(realm, ctx, function, kind));
}

void JSEventHandler::handleEvent(dom::EventTarget& currentTarget, dom::Event& event) {
  Realm* realm = callbackRealm();
  if (!realm) return;
  JSContext* ctx = context(*realm);
  JSValue self = toJS(*realm, &currentTarget);
  ExceptionState es;
  JSValue result;
  // Step 3 "special error event handling": an onerror handler of a global
  // (Kind::OnError) and an ErrorEvent of type error; step 4 then passes
  // (message, source, lineno, colno, error).
  bool specialError =
      kind_ == Kind::OnError && event.type() == "error" && std::strcmp(event.interfaceName(), "ErrorEvent") == 0;
  if (specialError) {
    auto& error = static_cast<dom::ErrorEvent&>(event);
    JSValue args[5] = {newString(ctx, error.message()), newString(ctx, error.filename()),
                       JS_NewUint32(ctx, error.lineno()), JS_NewUint32(ctx, error.colno()),
                       dupSlot(ctx, error.error())};
    result = invoke(self, 5, args, nullptr, es);
    for (JSValue& v : args) JS_FreeValue(ctx, v);
  } else {
    JSValue arg = toJS(*realm, &event);
    result = invoke(self, 1, &arg, nullptr, es);
    JS_FreeValue(ctx, arg);
  }
  JS_FreeValue(ctx, self);
  if (JS_IsException(result)) return;  // reported
  // Step 5: process the return value.
  Kind mode = specialError ? Kind::OnError : kind_ == Kind::OnError ? Kind::Normal : kind_;
  switch (mode) {
    case Kind::OnError:
      // Special error event handling: `true` cancels.
      if (JS_IsBool(result) && JS_VALUE_GET_BOOL(result)) event.preventDefault();
      break;
    case Kind::OnBeforeUnload: {
      // OnBeforeUnloadEventHandler returns DOMString? (undefined and null
      // are null; the conversion is part of invoking the callback, so a
      // throwing toString is reported). For a BeforeUnloadEvent of type
      // beforeunload a non-null value cancels the event and becomes its
      // returnValue unless one was set; a string never equals false, so
      // other events are left alone.
      if (JS_IsUndefined(result) || JS_IsNull(result)) break;
      std::optional<String> text = toStringValue(ctx, result);
      if (!text) {
        reportPendingException(ctx);
        break;
      }
      if (event.type() == "beforeunload" && std::strcmp(event.interfaceName(), "BeforeUnloadEvent") == 0) {
        event.preventDefault();
        auto& beforeUnload = static_cast<dom::BeforeUnloadEvent&>(event);
        if (beforeUnload.returnValueString().isEmpty()) beforeUnload.setReturnValueString(*text);
      }
      break;
    }
    case Kind::Normal:
      // Otherwise (an onerror handler given another event included): `false` cancels.
      if (JS_IsBool(result) && !JS_VALUE_GET_BOOL(result)) event.preventDefault();
      break;
  }
  JS_FreeValue(ctx, result);
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
