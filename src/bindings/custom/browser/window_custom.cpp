// Hand-written Window members (docs/design/js.md §6 "custom"): the timers (a TimerHandler is a function plus arguments
// or a string), top and parent (a WindowProxy across origins), opener, performance (with Chrome's performance.memory),
// navigator.userAgentData.getHighEntropyValues, and the child navigables behind the WindowProperties object.
#include <algorithm>
#include <vector>

#include "bindings/custom/dom/dom_glue.h"
#include "bindings/support/support.h"
#include "browser/bar_prop.h"
#include "browser/frame.h"
#include "browser/media_query_list.h"
#include "browser/navigator.h"
#include "browser/window.h"
#include "dom/execution_context.h"
#include "dom/timers.h"
#include "generated/bindings/wrapper_types.h"
#include "js/cross_origin.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "js/window_properties.h"
#include "webapi/crypto/crypto.h"
#include "webapi/performance/performance.h"

namespace web::bindings::custom {

namespace {

// --- timers (HTML §8.6) ------------------------------------------------------------------------------------------

// The JS side of an IDL TimerHandler: a Function plus its arguments, or a string of code. The values are realm roots
// (ARCHITECTURE.md §6.3): held by a non-wrappable object, never reported by traceJS, freed when the timer is cleared or
// at Runtime::shutdown.
class JSTimerHandler final : public dom::TimerHandler {
 public:
  JSTimerHandler(js::Realm& realm, js::ScriptValue function, std::vector<js::ScriptValue> args, String code)
      : realm_(&realm), runtime_(&realm.runtime()), function_(std::move(function)), args_(std::move(args)), code_(std::move(code)) {}

  // HTML §8.6 timer initialization steps, step 8 (the task's callback).
  void invoke(dom::ExecutionContext&) override {
    if (!js::Runtime::isLive(runtime_) || !runtime_->isRealmAlive(realm_) || !realm_->isAlive()) return;
    js::Realm& realm = *realm_;
    if (function_.isEmpty()) {
      // Step 8.2: a string handler is run as a classic script (the settings object's base URL, muted errors off).
      js::evaluateClassicScript(realm, code_, realm.baseURL(), 1);
      return;
    }
    JSContext* ctx = js::context(realm);
    js::Realm::Scope scope(realm);
    // Step 8.1: invoke the callback with the arguments, `this` = the global.
    std::vector<JSValue> argv;
    argv.reserve(args_.size());
    for (const js::ScriptValue& a : args_) argv.push_back(js::dupSlot(ctx, a.slot()));
    JSValue fn = js::dupSlot(ctx, function_.slot());
    JSValue result = JS_Call(ctx, fn, js::global(realm), static_cast<int>(argv.size()), argv.data());
    if (JS_IsException(result)) js::reportPendingException(ctx);
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, fn);
    for (JSValue v : argv) JS_FreeValue(ctx, v);
  }

 private:
  js::Realm* realm_;
  js::Runtime* runtime_;
  js::ScriptValue function_;
  std::vector<js::ScriptValue> args_;
  String code_;
};

// setTimeout(handler, timeout = 0, ...arguments) / setInterval: the timers of the relevant global's settings object.
JSValue setTimer(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, bool repeat, const char* prefix) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  ScriptWrappable* self = js::thisObject(ctx, thisVal, &kWindowWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  js::Realm* realm = js::realmFor(ctx);
  if (auto* window = static_cast<browser::Window*>(self); !realm || !realm->isAlive() || !window->frame()) return JS_NewInt32(ctx, 0);
  js::ScriptValue function;
  String code;
  if (JS_IsFunction(ctx, argv[0])) {
    function = js::copyValue(ctx, argv[0]);
  } else {
    code = js::toDOMString(ctx, argv[0], es);  // TimerHandler: (DOMString or Function)
    if (es.hadException()) return js::throwException(ctx, es);
  }
  int32_t timeout = argc > 1 ? js::toLong(ctx, argv[1], js::IntegerConversion::Normal, es) : 0;
  if (es.hadException()) return js::throwException(ctx, es);
  std::vector<js::ScriptValue> args;
  for (int i = 2; i < argc; ++i) args.push_back(js::copyValue(ctx, argv[i]));
  RefPtr<dom::TimerHandler> handler = adoptRef(new JSTimerHandler(*realm, std::move(function), std::move(args), std::move(code)));
  dom::DOMTimerManager& timers = static_cast<browser::Window*>(self)->document()->timers();
  return JS_NewInt32(ctx, repeat ? timers.setInterval(std::move(handler), timeout) : timers.setTimeout(std::move(handler), timeout));
}

// --- WindowProxy -------------------------------------------------------------------------------------------------

// What script of the current realm sees for `target`: its global, or a CrossOriginWindowProxy across origins
// (ARCHITECTURE.md §13: every file: iframe is cross-origin).
JSValue windowProxy(JSContext* ctx, browser::Window* target) {
  if (!target || !target->frame()) return JS_NULL;
  js::Realm* targetRealm = target->frame()->realm();
  if (!targetRealm || !targetRealm->isAlive()) return JS_NULL;
  js::Realm* current = js::realmFor(ctx);
  if (current && current != targetRealm) {
    dom::Document* document = current->document();
    auto* accessing = document && document->host() ? static_cast<browser::Frame*>(document->host()) : nullptr;
    if (accessing && !accessing->isSameOrigin(*target->frame())) return js::CrossOriginWindowProxy::create(*current, *targetRealm);
  }
  return JS_DupValue(ctx, js::global(*targetRealm));
}

// --- child navigables behind WindowProperties (HTML §7.2.2.3) ------------------------------------------------------

browser::Frame* frameOf(js::Realm& window) {
  if (window.globalKind() != js::Realm::GlobalKind::Window) return nullptr;
  return static_cast<browser::Window&>(window.globalObject()).frame();
}

std::vector<AtomicString> childNames(js::Realm& window) {
  std::vector<AtomicString> names;
  if (browser::Frame* frame = frameOf(window))
    for (const auto& child : frame->children())
      if (!child->browsingContextName().isEmpty()) names.push_back(AtomicString(child->browsingContextName()));
  return names;
}

JSValue proxyInRealm(js::Realm& accessing, browser::Frame& child) {
  child.markWindowExposed();   // a script now holds this child's window: it stays (detached) when the child goes
  js::Realm::Scope scope(accessing);
  return windowProxy(js::context(accessing), child.windowIfExists());
}

JSValue childByName(js::Realm& window, js::Realm& accessing, const AtomicString& name) {
  if (browser::Frame* frame = frameOf(window))
    for (const auto& child : frame->children())
      if (child->browsingContextName() == name.string()) return proxyInRealm(accessing, *child);
  return JS_UNDEFINED;
}

size_t childCount(js::Realm& window) {
  browser::Frame* frame = frameOf(window);
  return frame ? frame->children().size() : 0;
}

JSValue childAt(js::Realm& window, js::Realm& accessing, size_t index) {
  browser::Frame* frame = frameOf(window);
  if (!frame || index >= frame->children().size()) return JS_UNDEFINED;
  return proxyInRealm(accessing, *frame->children()[index]);
}

const js::WindowNamedFrames kNamedFrames = {&childNames, &childByName, &childCount, &childAt};

// HTML §7.2.2.3: window[i] is the i-th child navigable. There is no WindowProxy to answer it, so the global gets an own
// getter per index when a child is added; the getter reads the current list, so a removal needs no JS work (it runs inside
// a DOM mutation) and an index past the end reads undefined.
JSValue indexedFrameGetter(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*, int, JSValue* data) {
  // A C function with data runs in the realm that calls it (QuickJS), which is not the one whose frames are asked for when a script
  // reads `parent.frames[0]` or `iframe.contentWindow[0]`: the window is `this`, the caller's realm only wraps the answer.
  js::Realm* accessing = js::realmFor(ctx);
  if (!accessing) return JS_UNDEFINED;
  js::Realm* owner = nullptr;
  if (JS_IsObject(thisVal))
    if (js::Runtime* runtime = js::runtimeFor(ctx)) owner = runtime->realmForGlobal(JS_VALUE_GET_PTR(thisVal));
  if (!owner || !owner->isAlive()) owner = accessing;
  int32_t index = 0;
  JS_ToInt32(ctx, &index, data[0]);
  return childAt(*owner, *accessing, static_cast<size_t>(index));
}

void childFrameAdded(browser::Frame& parent) {
  js::Realm* realm = parent.realm();
  if (!realm || !realm->isAlive()) return;
  JSContext* ctx = js::context(*realm);
  uint32_t index = static_cast<uint32_t>(parent.children().size()) - 1;
  JSAtom atom = JS_NewAtomUInt32(ctx, index);
  if (JS_GetOwnProperty(ctx, nullptr, js::global(*realm), atom) == 0) {
    JSValue number = JS_NewInt32(ctx, static_cast<int32_t>(index));
    JSValue getter = JS_NewCFunctionData(ctx, &indexedFrameGetter, 0, 0, 1, &number);
    JS_DefinePropertyGetSet(ctx, js::global(*realm), atom, getter, JS_UNDEFINED, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
  }
  JS_FreeAtom(ctx, atom);
}

// The first use of a Window member (the generated Window.cpp references this file's functions) installs them.
[[maybe_unused]] const bool kFramesInstalled = (js::setWindowNamedFrames(&kNamedFrames), browser::Frame::setChildFrameHook(&childFrameAdded), true);

// --- performance.memory: Chrome's non-standard MemoryInfo, with fixed values (ARCHITECTURE.md §19) -----------------

JSValue memoryTotal(JSContext* ctx, JSValueConst) { return JS_NewFloat64(ctx, 10000000); }
JSValue memoryUsed(JSContext* ctx, JSValueConst) { return JS_NewFloat64(ctx, 10000000); }
JSValue memoryLimit(JSContext* ctx, JSValueConst) { return JS_NewFloat64(ctx, 4294705152); }

JSValue performanceMemory(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  ExceptionState es;
  if (!js::thisObject(ctx, thisVal, &kPerformanceWrapperTypeInfo, es)) return js::throwException(ctx, es);
  static const JSCFunctionListEntry kEntries[] = {
      JS_CGETSET_DEF2("totalJSHeapSize", memoryTotal, nullptr, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
      JS_CGETSET_DEF2("usedJSHeapSize", memoryUsed, nullptr, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
      JS_CGETSET_DEF2("jsHeapSizeLimit", memoryLimit, nullptr, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
      JS_PROP_STRING_DEF("[Symbol.toStringTag]", "MemoryInfo", JS_PROP_CONFIGURABLE),
  };
  JSValue proto = JS_NewObject(ctx);
  JS_SetPropertyFunctionList(ctx, proto, kEntries, 4);
  JSValue object = JS_NewObjectProto(ctx, proto);
  JS_FreeValue(ctx, proto);
  return object;
}

}  // namespace

}  // namespace web::bindings::custom

// --- External, hand-written so the realm's interface installation reaches this file --------------------------------

namespace web::bindings {

namespace {

JSValue externalNoOp(JSContext*, JSValueConst, int, JSValueConst*) { return JS_UNDEFINED; }
JSValue externalConstructor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "External");
  return support::throwIllegalConstructor(ctx);
}
void externalInstallPrototype(js::Realm& realm, JSValue proto) {
  static const JSCFunctionListEntry kEntries[] = {
      JS_CFUNC_DEF2("AddSearchProvider", 0, externalNoOp, JS_PROP_C_W_E),
      JS_CFUNC_DEF2("IsSearchProviderInstalled", 0, externalNoOp, JS_PROP_C_W_E),
  };
  JS_SetPropertyFunctionList(js::context(realm), proto, kEntries, 2);
}
void externalInstallInterface(js::Realm& realm, JSValue global) {
  JSContext* ctx = js::context(realm);
  JSValue object = support::createInterfaceObject(realm, kExternalWrapperTypeInfo, "External", 0, &externalConstructor);
  support::defineHidden(ctx, global, "External", object);
}
ScriptWrappable* externalToNative(void* opaque) { return static_cast<ScriptWrappable*>(opaque); }

// CSSOM View has no availLeft and availTop, but Chrome's Screen does (they stay 0: one screen, no browser UI).
JSValue screenZero(JSContext* ctx, JSValueConst) { return JS_NewInt32(ctx, 0); }

}  // namespace

extern const js::WrapperTypeInfo kExternalWrapperTypeInfo = {
    .interfaceName = "External", .parent = nullptr, .installPrototype = &externalInstallPrototype,
    .installInterface = &externalInstallInterface, .installUnforgeable = nullptr, .toNative = &externalToNative,
    .exotic = nullptr, .call = nullptr, .exposureMask = 1, .sameObjectSlotCount = 0, .serializable = nullptr,
    .isNode = false, .isGlobal = false, .isLegacyPlatformObject = false, .isActive = false};

void registerExternal() {
  browser::External::kWrapperTypeKey.info = &kExternalWrapperTypeInfo;
  js::registerWrapperTypeInfo(kExternalWrapperTypeInfo);
}

// Runs once per realm. Besides the interface: QuickJS's global has an own @@toStringTag "global" where Chrome's window
// reads "[object Window]" (the WindowProperties object would answer first otherwise), and Screen's two extra attributes
// have no IDL to claim.
void installExternal(js::Realm& realm) {
  if (!support::exposedIn(realm, 1, false)) return;
  kExternalWrapperTypeInfo.installInterface(realm, js::global(realm));
  JSContext* ctx = js::context(realm);
  JSAtom tag = js::wellKnownSymbol(ctx, "toStringTag");
  JS_DefinePropertyValue(ctx, js::global(realm), tag, JS_NewString(ctx, "Window"), JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, tag);
  JSValue screen = js::prototypeFor(realm, kScreenWrapperTypeInfo);
  if (JS_IsObject(screen)) {
    static const JSCFunctionListEntry kScreen[] = {
        JS_CGETSET_DEF2("availLeft", screenZero, nullptr, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
        JS_CGETSET_DEF2("availTop", screenZero, nullptr, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
    };
    JS_SetPropertyFunctionList(ctx, screen, kScreen, 2);
  }
  JS_FreeValue(ctx, screen);
}

}  // namespace web::bindings

namespace web::bindings::custom {

JSValue Window_setTimeout(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return setTimer(ctx, thisVal, argc, argv, false, "Failed to execute 'setTimeout' on 'Window': ");
}
JSValue Window_setInterval(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return setTimer(ctx, thisVal, argc, argv, true, "Failed to execute 'setInterval' on 'Window': ");
}

JSValue Window_get_top(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<browser::Window>(ctx, thisVal, &kWindowWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  return windowProxy(ctx, self->top());
}

JSValue Window_get_parent(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<browser::Window>(ctx, thisVal, &kWindowWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  return windowProxy(ctx, self->parent());
}

// HTML §7.2.2.2 opener: no window here has an opener, so the getter reads null until a script stores something; a
// non-null value replaces the attribute with a data property (the setter's "define own property" step).
JSValue Window_get_opener(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  if (!js::thisObject(ctx, thisVal, &kWindowWrapperTypeInfo, es)) return js::throwException(ctx, es);
  return JS_NULL;
}

JSValue Window_set_opener(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  if (!js::thisObject(ctx, thisVal, &kWindowWrapperTypeInfo, es)) return js::throwException(ctx, es);
  if (JS_IsNull(value)) return JS_UNDEFINED;
  JS_DefinePropertyValueStr(ctx, JS_IsUndefined(thisVal) ? js::global(*js::realmFor(ctx)) : thisVal, "opener", JS_DupValue(ctx, value), JS_PROP_C_W_E);
  return JS_UNDEFINED;
}

// window.performance, with performance.memory defined on the prototype the first time: it has no IDL to claim.
JSValue Window_get_performance(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<browser::Window>(ctx, thisVal, &kWindowWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  js::Realm& realm = support::relevantRealm(ctx, thisVal);
  JSValue proto = js::prototypeFor(realm, kPerformanceWrapperTypeInfo);
  JSAtom name = JS_NewAtom(ctx, "memory");
  if (JS_IsObject(proto) && !JS_HasProperty(ctx, proto, name)) {
    JSValue getter = JS_NewCFunction2(ctx, &performanceMemory, "get memory", 0, JS_CFUNC_generic, 0);
    JS_DefinePropertyGetSet(ctx, proto, name, getter, JS_UNDEFINED, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
  }
  JS_FreeAtom(ctx, name);
  JS_FreeValue(ctx, proto);
  return js::toJS(realm, &self->performance());
}

// Selection API §5: the object document.getSelection() returns. The DOM binding keeps its own per-document Selection
// (dom_glue.cpp), which must become Document::getSelection() before C++ editing sees the same one (contract request).
JSValue Window_getSelection(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<browser::Window>(ctx, thisVal, &kWindowWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (!self->frame() || !self->document()) return JS_NULL;
  return js::toJS(support::relevantRealm(ctx, thisVal), domglue::getSelection(*self->document()));
}

JSValue Navigator_get_languages(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<browser::Navigator>(ctx, thisVal, &kNavigatorWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (self->languagesArray().isEmpty()) {
    JSValue array = JS_NewArray(ctx);
    uint32_t index = 0;
    for (const String& language : self->languages()) JS_SetPropertyUint32(ctx, array, index++, js::newString(ctx, language));
    JS_FreezeObject(ctx, array);
    self->languagesArray().set(*self, js::copyValue(ctx, array));
    JS_FreeValue(ctx, array);
  }
  return js::toJS(ctx, self->languagesArray().get());
}

// WebCrypto §10.1.1 getRandomValues(array): an integer typed array, filled in place and returned.
JSValue Crypto_getRandomValues(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getRandomValues' on 'Crypto': ";
  auto* self = support::thisAs<webapi::Crypto>(ctx, thisVal, &kCryptoWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  std::optional<js::ArrayBufferViewRef> view = JS_IsArrayBuffer(argv[0]) ? std::nullopt : js::toArrayBufferViewRef(ctx, argv[0], es);
  if (es.hadException() || !view) {
    if (!es.hadException()) es.throwTypeError("parameter 1 is not of type 'ArrayBufferView'.");
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  if (view->elementType < 0 || view->elementType >= JS_TYPED_ARRAY_FLOAT16) {
    es.throwDOMException(DOMExceptionCode::TypeMismatchError, "The provided ArrayBufferView is of type 'Float' or is not a typed array.");
  } else {
    self->getRandomValues(view->bytes, es);
  }
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  return JS_DupValue(ctx, argv[0]);
}

// WebCrypto §14.3: every SubtleCrypto operation but digest() is not implemented; each returns a promise rejected with
// NotSupportedError (Chrome's message for an unrecognized algorithm) and never throws (WebIDL §3.6.9).
static JSValue subtleNotSupported(JSContext* ctx, JSValueConst thisVal, const char* operation) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<webapi::SubtleCrypto>(ctx, thisVal, &kSubtleCryptoWrapperTypeInfo, es);
  RefPtr<Promise> promise;
  if (self) {
    promise = self->notSupported(operation);
  } else {
    promise = Promise::rejected(PromiseRejection::from(es));
  }
  return js::toJSPromise(support::relevantRealm(ctx, thisVal), *promise);
}
#define WEBAPI_SUBTLE_UNSUPPORTED(name) \
  JSValue SubtleCrypto_##name(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) { return subtleNotSupported(ctx, thisVal, #name); }
WEBAPI_SUBTLE_UNSUPPORTED(encrypt)
WEBAPI_SUBTLE_UNSUPPORTED(decrypt)
WEBAPI_SUBTLE_UNSUPPORTED(sign)
WEBAPI_SUBTLE_UNSUPPORTED(verify)
WEBAPI_SUBTLE_UNSUPPORTED(generateKey)
WEBAPI_SUBTLE_UNSUPPORTED(deriveKey)
WEBAPI_SUBTLE_UNSUPPORTED(deriveBits)
WEBAPI_SUBTLE_UNSUPPORTED(importKey)
WEBAPI_SUBTLE_UNSUPPORTED(exportKey)
WEBAPI_SUBTLE_UNSUPPORTED(wrapKey)
WEBAPI_SUBTLE_UNSUPPORTED(unwrapKey)
#undef WEBAPI_SUBTLE_UNSUPPORTED

// CSSOM View §4.2 addListener(callback) / removeListener(callback): `change` listeners, null ignored.
static JSValue mqlListener(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, bool add) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<browser::MediaQueryList>(ctx, thisVal, &kMediaQueryListWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  if (argc < 1) {
    return support::throwNotEnoughArguments(
        ctx, add ? "Failed to execute 'addListener' on 'MediaQueryList': " : "Failed to execute 'removeListener' on 'MediaQueryList': ", 1, argc);
  }
  if (JS_IsNull(argv[0]) || JS_IsUndefined(argv[0])) return JS_UNDEFINED;
  if (!JS_IsObject(argv[0])) {
    es.throwTypeError("The provided value is not of type 'EventListener'.");
    return js::throwException(ctx, es);
  }
  RefPtr<js::JSEventListener> listener = js::JSEventListener::create(support::currentRealm(ctx), ctx, argv[0]);
  if (add) self->addListener(listener);
  else self->removeListener(listener.get());
  return JS_UNDEFINED;
}
JSValue MediaQueryList_addListener(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return mqlListener(ctx, thisVal, argc, argv, true);
}
JSValue MediaQueryList_removeListener(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return mqlListener(ctx, thisVal, argc, argv, false);
}

// User-Agent Client Hints §4.3 getHighEntropyValues(hints): the low-entropy members and each requested known hint,
// in the dictionary's order, as a promise (a resolved one: every value is known at once).
JSValue NavigatorUAData_getHighEntropyValues(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getHighEntropyValues' on 'NavigatorUAData': ";
  if (!js::thisObject(ctx, thisVal, &kNavigatorUADataWrapperTypeInfo, es)) return support::fail(ctx, es, true);
  js::Realm& realm = support::relevantRealm(ctx, thisVal);
  RefPtr<js::ScriptPromiseResolver> resolver = js::ScriptPromiseResolver::create(realm);
  if (argc < 1) {
    support::notEnoughArguments(es, prefix, 1, argc);
    resolver->reject(es);
    return js::toJS(ctx, resolver->promise());
  }
  std::vector<String> hints = js::toSequence<String>(ctx, argv[0], [](JSContext* c, JSValueConst v, ExceptionState& e) { return js::toDOMString(c, v, e); }, es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    resolver->reject(es);
    return js::toJS(ctx, resolver->promise());
  }
  auto wants = [&](const char* name) { return std::find(hints.begin(), hints.end(), String(name)) != hints.end(); };
  auto brands = [&](const std::vector<browser::NavigatorUABrandVersion>& list) {
    JSValue array = JS_NewArray(ctx);
    uint32_t index = 0;
    for (const auto& b : list) {
      JSValue entry = JS_NewObject(ctx);
      JS_SetPropertyStr(ctx, entry, "brand", js::newString(ctx, *b.brand));
      JS_SetPropertyStr(ctx, entry, "version", js::newString(ctx, *b.version));
      JS_SetPropertyUint32(ctx, array, index++, entry);
    }
    return array;
  };
  JSValue result = JS_NewObject(ctx);
  auto setString = [&](const char* name, const char* value) { JS_SetPropertyStr(ctx, result, name, js::newStringUtf8(ctx, value)); };
  if (wants("architecture")) setString("architecture", "arm");
  if (wants("bitness")) setString("bitness", "64");
  JS_SetPropertyStr(ctx, result, "brands", brands(browser::NavigatorUAData::lowEntropyBrands()));
  if (wants("formFactors")) {
    JSValue factors = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, factors, 0, js::newStringUtf8(ctx, "Desktop"));
    JS_SetPropertyStr(ctx, result, "formFactors", factors);
  }
  if (wants("fullVersionList")) JS_SetPropertyStr(ctx, result, "fullVersionList", brands(browser::NavigatorUAData::fullVersionList()));
  JS_SetPropertyStr(ctx, result, "mobile", JS_FALSE);
  if (wants("model")) setString("model", "");
  setString("platform", "macOS");
  if (wants("platformVersion")) setString("platformVersion", "15.6.1");
  if (wants("uaFullVersion")) setString("uaFullVersion", browser::NavigatorUAData::fullVersionList().back().version->toUtf8().c_str());
  if (wants("wow64")) JS_SetPropertyStr(ctx, result, "wow64", JS_FALSE);
  resolver->resolve(js::copyValue(ctx, result));
  JS_FreeValue(ctx, result);
  return js::toJS(ctx, resolver->promise());
}

}  // namespace web::bindings::custom
