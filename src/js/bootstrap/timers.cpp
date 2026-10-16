// Wave-0 setTimeout / setInterval / clearTimeout / clearInterval on
// ExecutionContext::timers() (HTML §8.6 "Timers"; the clamping and nesting
// rules live in dom::DOMTimerManager). Owner after wave 0: js-runtime-gc,
// superseded by browser-core's WindowOrWorkerGlobalScope binding.
#if CPP_HTML_ENABLE_JS

#include <vector>

#include "dom/execution_context.h"
#include "dom/timers.h"
#include "js/binding_support.h"
#include "js/bootstrap/bootstrap.h"
#include "js/exceptions.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"

namespace web::js::bootstrap {

namespace {

// The JS side of an IDL TimerHandler: a Function plus its arguments, or a
// string of code. The values are realm roots (ARCHITECTURE.md §6.3): held by
// a non-wrappable object, never reported by traceJS, freed when the timer is
// cleared or at Runtime::shutdown.
class JSTimerHandler final : public dom::TimerHandler {
 public:
  JSTimerHandler(Realm& realm, ScriptValue function, std::vector<ScriptValue> args, String code)
      : realm_(&realm),
        runtime_(&realm.runtime()),
        function_(std::move(function)),
        args_(std::move(args)),
        code_(std::move(code)) {}

  // HTML §8.6 timer initialization steps, step 8 (the task's callback).
  void invoke(dom::ExecutionContext&) override {
    if (!Runtime::isLive(runtime_) || !runtime_->isRealmAlive(realm_) || !realm_->isAlive()) return;
    Realm& realm = *realm_;
    if (function_.isEmpty()) {
      // Step 8.2: a string handler is run as a classic script (base URL of the
      // settings object, muted errors off).
      evaluateClassicScript(realm, code_, realm.baseURL(), 1);
      return;
    }
    JSContext* ctx = context(realm);
    Realm::Scope scope(realm);
    // Step 8.1: invoke the callback with the arguments, `this` = the global.
    std::vector<JSValue> argv;
    argv.reserve(args_.size());
    for (const ScriptValue& a : args_) argv.push_back(dupSlot(ctx, a.slot()));
    JSValue fn = dupSlot(ctx, function_.slot());
    JSValue result = JS_Call(ctx, fn, global(realm), static_cast<int>(argv.size()), argv.data());
    if (JS_IsException(result)) reportPendingException(ctx);  // "report the exception"
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, fn);
    for (JSValue v : argv) JS_FreeValue(ctx, v);
  }

 private:
  Realm* realm_;
  Runtime* runtime_;
  ScriptValue function_;
  std::vector<ScriptValue> args_;
  String code_;
};

// setTimeout(handler, timeout = 0, ...arguments) / setInterval (magic 1).
JSValue setTimerFunction(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int repeat) {
  Realm* realm = realmFor(ctx);
  if (!realm || !realm->isAlive()) return JS_NewInt32(ctx, 0);
  ExceptionState es;
  JSValueConst handler = argc > 0 ? argv[0] : JS_UNDEFINED;
  ScriptValue function;
  String code;
  if (JS_IsFunction(ctx, handler)) {
    function = copyValue(ctx, handler);
  } else {
    code = toDOMString(ctx, handler, es);  // TimerHandler: (DOMString or Function)
    if (es.hadException()) return throwException(ctx, es);
  }
  int32_t timeout = argc > 1 ? toLong(ctx, argv[1], IntegerConversion::Normal, es) : 0;
  if (es.hadException()) return throwException(ctx, es);
  std::vector<ScriptValue> args;
  for (int i = 2; i < argc; ++i) args.push_back(copyValue(ctx, argv[i]));
  auto timer = adoptRef(new JSTimerHandler(*realm, std::move(function), std::move(args), std::move(code)));
  dom::DOMTimerManager& timers = realm->executionContext().timers();
  int id = repeat ? timers.setInterval(timer, timeout) : timers.setTimeout(timer, timeout);
  return JS_NewInt32(ctx, id);
}

// clearTimeout(optional long id = 0) / clearInterval: one id space.
JSValue clearTimerFunction(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  Realm* realm = realmFor(ctx);
  if (!realm || !realm->isAlive()) return JS_UNDEFINED;
  ExceptionState es;
  int32_t id = argc > 0 ? toLong(ctx, argv[0], IntegerConversion::Normal, es) : 0;
  if (es.hadException()) return throwException(ctx, es);
  if (id > 0) realm->executionContext().timers().clearTimer(id);
  return JS_UNDEFINED;
}

}  // namespace

void installTimers(Realm&, JSContext* ctx, JSValueConst global) {
  struct Entry {
    const char* name;
    bool set;
    int repeat;
  };
  static const Entry kEntries[] = {{"setTimeout", true, 0},
                                   {"setInterval", true, 1},
                                   {"clearTimeout", false, 0},
                                   {"clearInterval", false, 0}};
  for (const Entry& e : kEntries) {
    if (isDefined(ctx, global, e.name)) continue;
    JSValue fn = e.set ? JS_NewCFunctionMagic(ctx, setTimerFunction, e.name, 1, JS_CFUNC_generic_magic, e.repeat)
                       : JS_NewCFunction2(ctx, clearTimerFunction, e.name, 0, JS_CFUNC_generic, 0);
    JS_DefinePropertyValueStr(ctx, global, e.name, fn, JS_PROP_C_W_E);
  }
}

}  // namespace web::js::bootstrap

#endif  // CPP_HTML_ENABLE_JS
