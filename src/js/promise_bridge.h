// web::Promise <-> JS promise bridge and ScriptPromiseResolver
// (docs/design/js.md §5, ARCHITECTURE.md §6.6).
//
// Public header: no QuickJS types (no_js.cpp implements it inertly).
//
// Because web::Promise is a ScriptWrappable, the bridged JS promise is its
// wrapper: converting the same web::Promise always gives the same JS object
// (JS_NewPromiseCapability on first conversion; the bridge installs itself as
// the Promise::Observer and settles the JS promise with the converted value).
// Code that must resolve with an arbitrary JS value (stream reads, IndexedDB
// results, Response.json() through JS_ParseJSON) uses ScriptPromiseResolver.
#pragma once

#include "base/exception_state.h"
#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "js/value.h"

namespace web::js {

class Realm;
class Runtime;

class ScriptPromiseResolver final : public RefCounted<ScriptPromiseResolver> {
 public:
  static RefPtr<ScriptPromiseResolver> create(Realm& realm);
  ~ScriptPromiseResolver() override;

  ScriptValue promise() const;
  Realm* realm() const;  // null once the realm is gone
  bool isSettled() const { return settled_; }

  void resolve(const ScriptValue& value);
  void resolveUndefined();
  // Resolves with JSON.parse(text) semantics (JS_ParseJSON: duplicate keys
  // and __proto__ as JSON.parse); a parse failure rejects with SyntaxError.
  void resolveWithJSON(const String& text);
  void reject(const ScriptValue& reason);
  void reject(DOMExceptionCode code, const String& message = String());
  void reject(ExceptionState& es);  // takes the exception out of `es`

 private:
  explicit ScriptPromiseResolver(Realm& realm);
  void settle(bool fulfil, const ScriptValue& value);
  Realm* realm_;
  Runtime* runtime_;
  // Realm roots (a non-wrappable holder): counted, never reported.
  JSValueSlot promise_, resolve_, reject_;
  bool settled_ = false;
};

// The bridged JS promise of `promise` in `realm`: the same JS object for the
// same web::Promise while script can observe it, settled when (or as soon
// as) the web::Promise settles (promise_bridge.cpp).
ScriptValue toScriptValue(Realm& realm, Promise& promise);
// A web::Promise that follows PromiseResolve(%Promise%, value) (promise-
// typed arguments, WebIDL §3.2.23): fulfilled with the JS value, or
// rejected with Kind::JSException and the reason. A bridged JS promise
// converts back to its own web::Promise.
RefPtr<Promise> promiseFromScriptValue(Realm& realm, const ScriptValue& value);

}  // namespace web::js
