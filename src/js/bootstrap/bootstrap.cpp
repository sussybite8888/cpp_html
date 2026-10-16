// Wave-0 bootstrap globals: installation order, window/self aliases and
// queueMicrotask (docs/design/js.md §10). Owner after wave 0: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/bootstrap/bootstrap.h"

#include "js/exceptions.h"
#include "js/realm.h"

namespace web::js {

namespace bootstrap {

bool isDefined(JSContext* ctx, JSValueConst global, const char* name) {
  JSAtom atom = JS_NewAtom(ctx, name);
  int has = JS_HasProperty(ctx, global, atom);  // own or inherited (registry prototypes)
  JS_FreeAtom(ctx, atom);
  return has > 0;
}

namespace {

// The getter of `window` / `self`: the realm's global (QuickJS has no
// WindowProxy; ARCHITECTURE.md §6.9). Works for any `this`, as Chrome's
// [LegacyUnforgeable] accessor on the global does.
JSValue globalGetter(JSContext* ctx, JSValueConst, int, JSValueConst*) { return JS_GetGlobalObject(ctx); }

// [Replaceable] setter (WebIDL §3.7.6.2): redefines the property as a data
// property with the assigned value.
JSValue replaceableSetter(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv, int magic,
                          JSValueConst* data) {
  JSValue g = JS_GetGlobalObject(ctx);
  JSValueConst target = JS_IsObject(thisValue) ? thisValue : g;
  JSValueConst name = data[0];
  JSAtom atom = JS_ValueToAtom(ctx, name);
  int r = JS_DefinePropertyValue(ctx, target, atom, JS_DupValue(ctx, argc > 0 ? argv[0] : JS_UNDEFINED),
                                 JS_PROP_C_W_E);
  JS_FreeAtom(ctx, atom);
  JS_FreeValue(ctx, g);
  return r < 0 ? JS_EXCEPTION : JS_UNDEFINED;
}

void defineGlobalAccessor(JSContext* ctx, JSValueConst global, const char* name, bool replaceable) {
  JSAtom atom = JS_NewAtom(ctx, name);
  JSValue getter = JS_NewCFunction2(ctx, globalGetter, name, 0, JS_CFUNC_generic, 0);
  JSValue setter = JS_UNDEFINED;
  int flags = JS_PROP_ENUMERABLE;
  if (replaceable) {
    JSValue nameValue = JS_NewString(ctx, name);
    setter = JS_NewCFunctionData(ctx, replaceableSetter, 1, 0, 1, &nameValue);
    JS_FreeValue(ctx, nameValue);
    flags |= JS_PROP_CONFIGURABLE;
  }
  JS_DefinePropertyGetSet(ctx, global, atom, getter, setter, flags);
  JS_FreeAtom(ctx, atom);
}

// HTML §8.1.7.2 queueMicrotask(callback): queue a microtask that invokes
// callback with « » and "report".
JSValue queueMicrotaskFunction(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  if (argc < 1 || !JS_IsFunction(ctx, argv[0]))
    return JS_ThrowTypeError(ctx,
                             "Failed to execute 'queueMicrotask' on 'Window': The callback provided as parameter 1 "
                             "is not a function.");
  if (!enqueueCallbackJob(ctx, argv[0])) return JS_EXCEPTION;
  return JS_UNDEFINED;
}

}  // namespace

// HTML §7.2.2 `window` ([LegacyUnforgeable]: non-configurable) and `self`
// ([Replaceable]); worker globals get `self` only (HTML §10.2.1).
void installWindowAliases(Realm& realm, JSContext* ctx, JSValueConst global) {
  if (realm.globalKind() == Realm::GlobalKind::Window && !isDefined(ctx, global, "window"))
    defineGlobalAccessor(ctx, global, "window", false);
  if (!isDefined(ctx, global, "self")) defineGlobalAccessor(ctx, global, "self", true);
}

void installQueueMicrotask(Realm&, JSContext* ctx, JSValueConst global) {
  if (isDefined(ctx, global, "queueMicrotask")) return;
  JS_DefinePropertyValueStr(ctx, global, "queueMicrotask",
                            JS_NewCFunction2(ctx, queueMicrotaskFunction, "queueMicrotask", 1, JS_CFUNC_generic, 0),
                            JS_PROP_C_W_E);
}

}  // namespace bootstrap

// Runs after the generated registry; every installer skips names the
// registry (or an earlier installer) defined.
void installBootstrapGlobals(Realm& realm) {
  JSContext* ctx = context(realm);
  JSValueConst g = global(realm);
  bootstrap::installWindowAliases(realm, ctx, g);
  bootstrap::installTimers(realm, ctx, g);
  bootstrap::installQueueMicrotask(realm, ctx, g);
  bootstrap::installConsole(realm, ctx, g);
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
