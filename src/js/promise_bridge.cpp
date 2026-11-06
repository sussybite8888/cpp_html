// The web::Promise <-> JS promise bridge and ScriptPromiseResolver
// (docs/design/js.md §5, ARCHITECTURE.md §6.6, ECMA-262 §27.2, WebIDL
// §3.2.23 and §3.6.9). Owner: js-runtime-gc.
//
// A JS promise is a built-in object that cannot carry WrapperData, so the
// wrapper of a web::Promise is a hidden "holder" wrapper whose
// [SameObject] slots hold [JS promise, resolve, reject] (counted, marked by
// the holder's gc_mark), and the JS promise keeps the holder alive through
// a private-symbol property (invisible to script). Promise <-> holder is an
// ordinary collectable cycle; the holder's strong reference keeps the
// web::Promise alive while script can observe the JS promise. toJS of the
// same web::Promise therefore returns the same JS promise while it is
// alive; when script dropped it, a later conversion creates a fresh one
// (unobservable). Settlement: the holder registers one shared
// Promise::Observer that resolves or rejects the JS promise in the holder's
// realm and then drops the resolving functions.
#if CPP_HTML_ENABLE_JS

#include "js/promise_bridge.h"

#include <unordered_map>
#include <vector>

#include "dom/promise_hooks.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"
#include "js/wrapper.h"

namespace web::js {

namespace {

enum Slot : uint8_t { kJSPromise = 0, kResolve = 1, kReject = 2 };

ScriptWrappable* holderToNative(void* opaque) { return static_cast<ScriptWrappable*>(opaque); }

constexpr WrapperTypeInfo kPromiseBridgeType{.interfaceName = "PromiseBridge",
                                             .toNative = holderToNative,
                                             .exposureMask = kExposedWindow | kExposedDedicatedWorker,
                                             .sameObjectSlotCount = 3};

JSAtom holderAtom(JSContext* ctx) {
  Runtime::State& s = runtimeFor(ctx)->state();
  if (!s.promiseHolderAtom) {
    JSValue symbol = JS_NewPrivateSymbol(ctx, "promise bridge");
    s.promiseHolderAtom = JS_ValueToAtom(ctx, symbol);
    JS_FreeValue(ctx, symbol);
  }
  return s.promiseHolderAtom;
}

// --- pending holds (ARCHITECTURE.md section 6.5, "active" wrappers) ---------------------------------------------
//
// A bridged web::Promise that is still pending keeps its JS promise (and every reaction script attached to it)
// alive for as long as native code can still settle it: `fetch(url).then(cb)` drops the JS promise right away,
// and without a root the next collection frees the promise together with `cb`. The hold is a counted root of the
// JS promise (a JSValueSlot, freed at shutdown) that exists exactly while the web::Promise is pending AND has an
// owner besides its own holder wrapper (refCount() > 1: a FetchController, a FontFace, a stream read ...). A
// pending promise nobody can settle any more is not held, so it stays collectable. Entries are dropped when the
// promise settles, and swept (settled, orphaned or realm gone) as the table grows.
struct PendingHold {
  JSValueSlot slot;
  Realm* realm;
  uint64_t serial;
};

std::unordered_map<Promise*, PendingHold>& pendingHolds() {
  thread_local std::unordered_map<Promise*, PendingHold> holds;
  return holds;
}

size_t& pendingSweepThreshold() {
  thread_local size_t threshold = 64;
  return threshold;
}

void releaseHolds(std::vector<JSValueSlot>& doomed) { doomed.clear(); }  // freed here, outside any table iteration

void sweepPendingHolds() {
  auto& holds = pendingHolds();
  std::vector<JSValueSlot> doomed;
  for (auto it = holds.begin(); it != holds.end();) {
    Promise* promise = it->first;
    bool keep = promise->isPending() && promise->refCount() > 1 && liveRealm(it->second.realm, it->second.serial);
    if (keep) {
      ++it;
    } else {
      doomed.push_back(std::move(it->second.slot));
      it = holds.erase(it);
    }
  }
  releaseHolds(doomed);
  pendingSweepThreshold() = std::max<size_t>(64, holds.size() * 2);
}

void dropPendingHold(Promise& promise) {
  auto& holds = pendingHolds();
  auto it = holds.find(&promise);
  if (it == holds.end()) return;
  JSValueSlot doomed = std::move(it->second.slot);
  holds.erase(it);
}  // `doomed` is freed here, after the table no longer names it

void addPendingHold(Realm& realm, Promise& promise, JSContext* ctx, JSValueConst jsPromise) {
  if (!promise.isPending() || promise.refCount() <= 1) return;
  auto& holds = pendingHolds();
  if (holds.size() >= pendingSweepThreshold()) sweepPendingHolds();
  PendingHold& hold = holds[&promise];
  setSlot(hold.slot, ctx, jsPromise);
  hold.realm = &realm;
  hold.serial = realm.serial();
}

// Promises marked handled before script asked for them (a failed FontFace.loaded): the registry owns a reference, so
// the key cannot be recycled; entries nobody else references any more are swept.
std::unordered_map<Promise*, RefPtr<Promise>>& handledPromises() {
  thread_local std::unordered_map<Promise*, RefPtr<Promise>> handled;
  return handled;
}

JSValue noopReaction(JSContext*, JSValueConst, int, JSValueConst*) { return JS_UNDEFINED; }

// HTML section 8.1.7.3 "mark a promise as handled": a then() with a rejection reaction makes the host's
// HostPromiseRejectionTracker see the handler, so no unhandledrejection event fires.
void attachNoopRejectionHandler(JSContext* ctx, JSValueConst jsPromise) {
  JSValue handler = JS_NewCFunction(ctx, noopReaction, "", 1);
  JSValue derived = JS_PromiseThen(ctx, jsPromise, JS_UNDEFINED, handler);
  if (JS_IsException(derived)) JS_FreeValue(ctx, JS_GetException(ctx));
  JS_FreeValue(ctx, derived);
  JS_FreeValue(ctx, handler);
}

class BridgeObserver final : public Promise::Observer {
 public:
  void promiseSettled(Promise& promise) override {
    void* holder = promise.wrapperObject();
    WrapperData* data = holder ? wrapperDataOf(JS_MKPTR(JS_TAG_OBJECT, holder)) : nullptr;
    Realm* realm = data ? liveRealm(data->relevantRealm, data->realmSerial) : nullptr;
    if (!realm || realm->runtime().inGC() || JS_IsUndefined(data->sameObjectSlots[kResolve])) {
      if (!realm || !realm->runtime().inGC()) dropPendingHold(promise);
      return;
    }
    RefPtr<Promise> keep(&promise);
    JSContext* ctx = context(*realm);
    bool fulfilled = promise.state() == Promise::State::Fulfilled;
    JSValue arg = fulfilled ? toJS(*realm, promise.value()) : rejectionToJS(ctx, promise.rejection());
    // Detach the resolving functions first: the call may re-enter.
    JSValue resolve = data->sameObjectSlots[kResolve];
    JSValue reject = data->sameObjectSlots[kReject];
    data->sameObjectSlots[kResolve] = JS_UNDEFINED;
    data->sameObjectSlots[kReject] = JS_UNDEFINED;
    JSValue result = JS_Call(ctx, fulfilled ? resolve : reject, JS_UNDEFINED, 1, &arg);
    if (JS_IsException(result)) reportPendingException(ctx);
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, arg);
    JS_FreeValue(ctx, resolve);
    JS_FreeValue(ctx, reject);
    dropPendingHold(promise);  // settled: script's own references (or none) decide the JS promise's lifetime now
  }
};

BridgeObserver& bridgeObserver() {
  static auto* observer = new BridgeObserver();
  return *observer;
}

// The closures that settle a web::Promise from a JS promise own a reference.
void derefPromise(void* opaque) { static_cast<Promise*>(opaque)->deref(); }

}  // namespace

void markPromiseHandledImpl(Promise& promise);

void installPromiseBridgeType() {
  Promise::kWrapperTypeKey.info = &kPromiseBridgeType;
  dom::setPromiseHandledHook(&markPromiseHandledImpl);
}

JSValue rejectionToJS(JSContext* ctx, const PromiseRejection& rejection) {
  using Kind = ExceptionState::Kind;
  switch (rejection.kind) {
    case Kind::JSException: return dupSlot(ctx, rejection.reason);
    case Kind::DOMException: return createDOMException(ctx, rejection.code, rejection.message);
    case Kind::SecurityError: return createDOMException(ctx, DOMExceptionCode::SecurityError, rejection.message);
    case Kind::None: return JS_UNDEFINED;
    default: return createSimpleError(ctx, rejection.kind, rejection.message);
  }
}

// toJS for web::Promise (wrapper.cpp dispatches here).
JSValue promiseToJS(Realm& realm, Promise& promise) {
  if (!realm.isAlive()) return JS_NULL;
  JSContext* ctx = context(realm);
  if (void* holder = promise.wrapperObject()) {
    if (WrapperData* data = wrapperDataOf(JS_MKPTR(JS_TAG_OBJECT, holder)))
      return JS_DupValue(ctx, data->sameObjectSlots[kJSPromise]);
  }
  JSValue holder = createWrapperObject(realm, promise, kPromiseBridgeType, JS_NULL);
  if (!JS_IsObject(holder)) return holder;
  WrapperData* data = wrapperDataOf(holder);
  JSValue funcs[2];
  JSValue jsPromise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(jsPromise)) {
    JS_FreeValue(ctx, holder);
    return jsPromise;
  }
  data->sameObjectSlots[kJSPromise] = JS_DupValue(ctx, jsPromise);
  data->sameObjectSlots[kResolve] = funcs[0];
  data->sameObjectSlots[kReject] = funcs[1];
  // The JS promise keeps the holder (hence the web::Promise) alive.
  JS_DefinePropertyValue(ctx, jsPromise, holderAtom(ctx), holder, 0);
  promise.setObserver(&bridgeObserver());  // settles now if already settled
  addPendingHold(realm, promise, ctx, jsPromise);
  if (auto handled = handledPromises().find(&promise); handled != handledPromises().end()) {
    attachNoopRejectionHandler(ctx, jsPromise);
    handledPromises().erase(handled);
  }
  return jsPromise;
}

void markPromiseHandledImpl(Promise& promise) {
  if (void* holder = promise.wrapperObject()) {
    WrapperData* data = wrapperDataOf(JS_MKPTR(JS_TAG_OBJECT, holder));
    Realm* realm = data ? liveRealm(data->relevantRealm, data->realmSerial) : nullptr;
    if (realm && !realm->runtime().inGC()) attachNoopRejectionHandler(context(*realm), data->sameObjectSlots[kJSPromise]);
    return;
  }
  auto& handled = handledPromises();
  if (handled.size() >= 32) {
    for (auto it = handled.begin(); it != handled.end();) it = it->second->refCount() <= 1 ? handled.erase(it) : std::next(it);
  }
  handled.emplace(&promise, RefPtr<Promise>(&promise));
}

// --- ScriptPromiseResolver -------------------------------------------------------------

RefPtr<ScriptPromiseResolver> ScriptPromiseResolver::create(Realm& realm) {
  return adoptRef(new ScriptPromiseResolver(realm));
}

ScriptPromiseResolver::ScriptPromiseResolver(Realm& realm) : realm_(&realm), runtime_(&realm.runtime()) {
  if (!realm.isAlive()) return;
  JSContext* ctx = context(realm);
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    settled_ = true;
    return;
  }
  // The holder is not wrappable: the slots act as realm roots (linked into the
  // Runtime's live list, freed at shutdown), ARCHITECTURE.md §6.4.
  adoptIntoSlot(promise_, ctx, promise);
  adoptIntoSlot(resolve_, ctx, funcs[0]);
  adoptIntoSlot(reject_, ctx, funcs[1]);
}

ScriptPromiseResolver::~ScriptPromiseResolver() = default;

Realm* ScriptPromiseResolver::realm() const {
  if (!Runtime::isLive(runtime_) || !runtime_->isRealmAlive(realm_) || !realm_->isAlive()) return nullptr;
  return realm_;
}

ScriptValue ScriptPromiseResolver::promise() const { return ScriptValue(promise_); }

// ECMA-262 §27.2.1.3 promise resolve / reject functions (each settles once).
void ScriptPromiseResolver::settle(bool fulfil, const ScriptValue& value) {
  Realm* r = realm();
  if (settled_ || !r) return;
  settled_ = true;
  JSContext* ctx = context(*r);
  JSValue fn = dupSlot(ctx, fulfil ? resolve_ : reject_);
  JSValue arg = dupSlot(ctx, value.slot());
  JSValue result = JS_Call(ctx, fn, JS_UNDEFINED, 1, &arg);
  if (JS_IsException(result)) reportPendingException(ctx);
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, arg);
  JS_FreeValue(ctx, fn);
  resolve_.clear();
  reject_.clear();
}

void ScriptPromiseResolver::resolve(const ScriptValue& value) { settle(true, value); }
void ScriptPromiseResolver::resolveUndefined() { settle(true, ScriptValue()); }
void ScriptPromiseResolver::reject(const ScriptValue& reason) { settle(false, reason); }

void ScriptPromiseResolver::resolveWithJSON(const String& text) {
  Realm* r = realm();
  if (settled_ || !r) return;
  JSContext* ctx = context(*r);
  std::string utf8 = text.toUtf8();  // NUL-terminated, as JS_ParseJSON requires
  JSValue parsed = JS_ParseJSON(ctx, utf8.c_str(), utf8.size(), "<json>");
  if (JS_IsException(parsed)) {
    reject(adopt(ctx, JS_GetException(ctx)));  // the SyntaxError
    return;
  }
  resolve(adopt(ctx, parsed));
}

void ScriptPromiseResolver::reject(DOMExceptionCode code, const String& message) {
  Realm* r = realm();
  if (settled_ || !r) return;
  JSContext* ctx = context(*r);
  reject(adopt(ctx, createDOMException(ctx, code, message)));
}

void ScriptPromiseResolver::reject(ExceptionState& es) {
  Realm* r = realm();
  if (settled_ || !r) {
    es.clear();
    return;
  }
  JSContext* ctx = context(*r);
  reject(adopt(ctx, exceptionToValue(ctx, es)));
}

// --- conversions -----------------------------------------------------------------------

ScriptValue toScriptValue(Realm& realm, Promise& promise) {
  if (!realm.isAlive()) return ScriptValue();
  return adopt(context(realm), promiseToJS(realm, promise));
}

// WebIDL §3.2.23 "converting an ECMAScript value to Promise<T>": the
// web::Promise follows PromiseResolve(%Promise%, V). A bridged JS promise
// converts back to its own web::Promise.
RefPtr<Promise> promiseFromScriptValue(Realm& realm, const ScriptValue& value) {
  if (!realm.isAlive()) return Promise::resolved(PromiseValue(value.slot()));
  JSContext* ctx = context(realm);
  JSValueConst v = raw(value);
  if (JS_IsPromise(v)) {
    JSValue holder = JS_GetProperty(ctx, v, holderAtom(ctx));
    WrapperData* data = wrapperDataOf(holder);
    RefPtr<Promise> own;
    if (data && data->type == &kPromiseBridgeType) own = RefPtr<Promise>(static_cast<Promise*>(data->object));
    JS_FreeValue(ctx, holder);
    if (own) return own;
  }
  JSValue funcs[2];
  JSValue jsPromise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(jsPromise)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return Promise::resolved(PromiseValue(value.slot()));
  }
  JSValue r = JS_Call(ctx, funcs[0], JS_UNDEFINED, 1, &v);  // resolve(V): follows thenables
  JS_FreeValue(ctx, r);
  JS_FreeValue(ctx, funcs[0]);
  JS_FreeValue(ctx, funcs[1]);
  RefPtr<Promise> result = Promise::create();
  auto reaction = [](JSContext* c, JSValueConst, int argc, JSValueConst* argv, int magic, void* opaque) -> JSValue {
    auto* promise = static_cast<Promise*>(opaque);
    JSValueSlot slot;
    setSlot(slot, c, argc > 0 ? argv[0] : JS_UNDEFINED);
    if (magic == 0) {
      promise->resolve(PromiseValue(std::move(slot)));
    } else {
      PromiseRejection rejection;
      rejection.kind = ExceptionState::Kind::JSException;
      rejection.reason = std::move(slot);
      promise->reject(std::move(rejection));
    }
    return JS_UNDEFINED;
  };
  result->ref();
  JSValue onFulfilled = JS_NewCClosure(ctx, reaction, "", derefPromise, 1, 0, result.get());
  result->ref();
  JSValue onRejected = JS_NewCClosure(ctx, reaction, "", derefPromise, 1, 1, result.get());
  JSValue derived = JS_PromiseThen(ctx, jsPromise, onFulfilled, onRejected);
  if (JS_IsException(derived)) JS_FreeValue(ctx, JS_GetException(ctx));
  JS_FreeValue(ctx, derived);
  JS_FreeValue(ctx, onFulfilled);
  JS_FreeValue(ctx, onRejected);
  JS_FreeValue(ctx, jsPromise);
  return result;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
