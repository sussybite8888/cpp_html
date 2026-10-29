// EventTarget.addEventListener / removeEventListener (DOM section 2.7) and event handler IDL attributes
// (HTML section 8.1.8.1) on dom interfaces that store no handler map themselves (AbortSignal, ShadowRoot).
#include "bindings/support/support.h"
#include "dom/abort_controller.h"
#include "dom/event_target.h"
#include "dom/shadow_root.h"
#include "generated/bindings/wrapper_types.h"
#include "js/callback.h"

namespace web::bindings::custom {

namespace {

// WebIDL section 3.2.17 conversion of AddEventListenerOptions (members in lexicographic order: capture, once,
// passive, signal) or, for any non-object, the boolean `capture`.
bool parseOptions(JSContext* ctx, JSValueConst v, bool add, dom::AddEventListenerOptions& out, ExceptionState& es) {
  if (!JS_IsObject(v)) {
    out.capture = js::toBoolean(ctx, v, es);
    return !es.hadException();
  }
  auto member = [&](const char* name, bool& flag, bool* specified) {
    JSValue value = JS_GetPropertyStr(ctx, v, name);
    if (JS_IsException(value)) {
      js::capturePendingException(ctx, es);
      return false;
    }
    if (!JS_IsUndefined(value)) {
      flag = js::toBoolean(ctx, value, es);
      if (specified) *specified = true;
    }
    JS_FreeValue(ctx, value);
    return !es.hadException();
  };
  if (!member("capture", out.capture, nullptr)) return false;
  if (!add) return true;
  if (!member("once", out.once, nullptr) || !member("passive", out.passive, &out.passiveSpecified)) return false;
  JSValue signal = JS_GetPropertyStr(ctx, v, "signal");
  if (JS_IsException(signal)) {
    js::capturePendingException(ctx, es);
    return false;
  }
  if (!JS_IsUndefined(signal)) {
    ScriptWrappable* object = support::unwrapInterface(ctx, signal, &kAbortSignalWrapperTypeInfo);
    if (!object) {
      es.throwTypeError("Failed to read the 'signal' property from 'AddEventListenerOptions': Failed to convert value to 'AbortSignal'.");
    } else {
      out.signal = static_cast<dom::AbortSignal*>(object);
    }
  }
  JS_FreeValue(ctx, signal);
  return !es.hadException();
}

JSValue addOrRemove(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, bool add) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = add ? "Failed to execute 'addEventListener' on 'EventTarget': "
                           : "Failed to execute 'removeEventListener' on 'EventTarget': ";
  auto* self = support::thisAs<dom::EventTarget>(ctx, thisVal, &kEventTargetWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  AtomicString type = js::toAtomicString(ctx, argv[0], es);
  RefPtr<js::JSEventListener> listener;
  if (!es.hadException() && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) {
    if (support::checkCallbackInterface(ctx, argv[1], es))  // EventListener? callback interface: any object
      listener = js::JSEventListener::create(support::currentRealm(ctx), ctx, argv[1]);
  }
  dom::AddEventListenerOptions options;
  if (!es.hadException() && !support::missing(argc, argv, 2)) parseOptions(ctx, argv[2], add, options, es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  if (!listener) return JS_UNDEFINED;  // DOM section 2.7 step 1: a null callback is ignored
  if (add) self->addEventListener(type, listener, options);
  else self->removeEventListener(type, *listener, options.capture);
  return JS_UNDEFINED;
}

// The "attribute handler" listener of `type` registered on `target`, or null (HTML section 8.1.8.1 "event handler
// event listener"): the JSEventHandler created by the setter below.
dom::EventListener* findHandler(dom::EventTarget& target, const AtomicString& type) {
  for (const dom::RegisteredListener& l : target.listeners())
    if (!l.removed && l.type == type && l.callback && l.callback->isAttributeHandler()) return l.callback.get();
  return nullptr;
}

JSValue handlerGet(JSContext* ctx, JSValueConst thisVal, const js::WrapperTypeInfo* info, const char* type) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<dom::EventTarget>(ctx, thisVal, info, es);
  if (!self) return js::throwException(ctx, es);
  return support::eventHandlerToJS(ctx, findHandler(*self, AtomicString(type)));
}

// Deliberate deviation: replacing a handler removes and re-adds it, so it moves to the end of the listener
// order instead of keeping its slot (the dom listener list has no replace operation).
JSValue handlerSet(JSContext* ctx, JSValueConst thisVal, JSValueConst value, const js::WrapperTypeInfo* info,
                   const char* type) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<dom::EventTarget>(ctx, thisVal, info, es);
  if (!self) return js::throwException(ctx, es);
  AtomicString name(type);
  if (dom::EventListener* old = findHandler(*self, name)) self->removeEventListener(name, *old, false);
  if (RefPtr<dom::EventListener> handler = support::toEventHandler(ctx, value, js::JSEventHandler::Kind::Normal))
    self->addEventListener(name, handler, dom::AddEventListenerOptions());
  return JS_UNDEFINED;
}

}  // namespace

JSValue EventTarget_addEventListener(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return addOrRemove(ctx, thisVal, argc, argv, true);
}
JSValue EventTarget_removeEventListener(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return addOrRemove(ctx, thisVal, argc, argv, false);
}

JSValue AbortSignal_get_onabort(JSContext* ctx, JSValueConst thisVal) {
  return handlerGet(ctx, thisVal, &kAbortSignalWrapperTypeInfo, "abort");
}
JSValue AbortSignal_set_onabort(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  return handlerSet(ctx, thisVal, value, &kAbortSignalWrapperTypeInfo, "abort");
}
JSValue ShadowRoot_get_onslotchange(JSContext* ctx, JSValueConst thisVal) {
  return handlerGet(ctx, thisVal, &kShadowRootWrapperTypeInfo, "slotchange");
}
JSValue ShadowRoot_set_onslotchange(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  return handlerSet(ctx, thisVal, value, &kShadowRootWrapperTypeInfo, "slotchange");
}

}  // namespace web::bindings::custom
