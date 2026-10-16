// ScriptPromiseResolver and the web::Promise bridge (docs/design/js.md §5,
// ARCHITECTURE.md §6.6, ECMA-262 §27.2.1.5 NewPromiseCapability).
// Owner after wave 0: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/promise_bridge.h"

#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"

namespace web::js {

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

ScriptValue toScriptValue(Realm& realm, Promise& promise) {
  if (!realm.isAlive()) return ScriptValue();
  RefPtr<ScriptPromiseResolver> resolver = ScriptPromiseResolver::create(realm);
  JSContext* ctx = context(realm);
  if (promise.state() == Promise::State::Fulfilled) {
    resolver->resolve(adopt(ctx, toJS(realm, promise.value())));
  } else if (promise.state() == Promise::State::Rejected) {
    const PromiseRejection& r = promise.rejection();
    if (r.kind == ExceptionState::Kind::JSException) {
      resolver->reject(ScriptValue(r.reason));
    } else if (r.kind == ExceptionState::Kind::DOMException || r.kind == ExceptionState::Kind::SecurityError) {
      resolver->reject(r.kind == ExceptionState::Kind::SecurityError ? DOMExceptionCode::SecurityError : r.code,
                       r.message);
    } else {
      resolver->reject(adopt(ctx, createSimpleError(ctx, r.kind, r.message)));
    }
  }
  return resolver->promise();
}

RefPtr<Promise> promiseFromScriptValue(Realm& realm, const ScriptValue& value) {
  // WebIDL §3.2.23 step 1 (PromiseResolve): a non-thenable resolves at once.
  if (!value.isObject()) return Promise::resolved(PromiseValue(value.slot()));
  if (realm.isAlive()) {
    JSContext* ctx = context(realm);
    JSValue then = JS_GetPropertyStr(ctx, raw(value), "then");
    bool thenable = JS_IsFunction(ctx, then);
    if (JS_IsException(then)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, then);
    if (!thenable) return Promise::resolved(PromiseValue(value.slot()));
  }
  return Promise::create();
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
