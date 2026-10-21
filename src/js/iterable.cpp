// Iterable, setlike, maplike and async iterable declarations (WebIDL
// §3.7.9-§3.7.12, docs/design/js.md §5): default iterator objects whose
// next() re-reads the live C++ object, forEach, the setlike / maplike
// methods over a C++-owned ordered collection, and default asynchronous
// iterator objects with the ongoing-promise chaining of §3.7.10.2.
// Owner: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include <mutex>
#include <string>
#include <unordered_map>

#include "base/promise.h"
#include "js/binding_support.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"

namespace web::js {

namespace {

enum class Mode : uint8_t { Step, Pair, Setlike, Maplike, Async };

// What a closure of an installed method needs: the ops and the interface
// whose objects are valid `this` values. One per ops object, process-wide.
struct Binding {
  Mode mode;
  const void* ops;
  const WrapperTypeInfo* interface;
};

const Binding* bindingFor(Mode mode, const void* ops, const WrapperTypeInfo* interface) {
  static std::mutex mutex;
  static auto* bindings = new std::unordered_map<const void*, Binding*>();
  std::lock_guard<std::mutex> lock(mutex);
  Binding*& b = (*bindings)[ops];
  if (!b) b = new Binding{mode, ops, interface};
  return b;
}

struct IteratorData {
  JSValue target;  // counted (marked by the class's gc_mark)
  uint32_t index;
  IterationKind kind;
  Mode mode;
  IteratorStep step;
  const void* key;  // the interface binding the iterator prototype belongs to
};

char kIteratorClassKey;
char kAsyncIteratorClassKey;

void iteratorFinalizer(JSRuntime* rt, JSValueConst value) {
  JSClassID id = 0;
  auto* data = static_cast<IteratorData*>(JS_GetAnyOpaque(value, &id));
  if (!data) return;
  JS_FreeValueRT(rt, data->target);
  delete data;
}

void iteratorMark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc) {
  JSClassID id = 0;
  if (auto* data = static_cast<IteratorData*>(JS_GetAnyOpaque(value, &id))) JS_MarkValue(rt, data->target, markFunc);
}

JSClassID iteratorClass(JSContext* ctx) {
  JSClassDef def{};
  def.class_name = "Iterator";
  def.finalizer = iteratorFinalizer;
  def.gc_mark = iteratorMark;
  return internalClassId(JS_GetRuntime(ctx), &kIteratorClassKey, def);
}

JSValue iterResult(JSContext* ctx, JSValue value, bool done) {
  JSValue result = JS_NewObject(ctx);
  if (JS_IsException(result)) {
    JS_FreeValue(ctx, value);
    return result;
  }
  JS_DefinePropertyValueStr(ctx, result, "value", value, JS_PROP_C_W_E);
  JS_DefinePropertyValueStr(ctx, result, "done", JS_NewBool(ctx, done), JS_PROP_C_W_E);
  return result;
}

JSValue pairArray(JSContext* ctx, JSValue key, JSValue value) {
  JSValue items[2] = {key, value};
  return JS_NewArrayFrom(ctx, 2, items);  // takes ownership
}

// The native object of `thisValue` if it implements binding->interface.
ScriptWrappable* thisNative(JSContext* ctx, JSValueConst thisValue, const Binding* binding) {
  WrapperData* data = wrapperDataOf(thisValue);
  if (data && data->object && inheritsFrom(data->type, binding->interface)) return data->object;
  JS_ThrowTypeError(ctx, "Illegal invocation");
  return nullptr;
}

void defineMethod(JSContext* ctx, JSValueConst object, const char* name, JSValue function, bool enumerable = true) {
  JS_DefinePropertyValueStr(ctx, object, name, function,
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE | (enumerable ? JS_PROP_ENUMERABLE : 0));
}

void defineSymbolMethod(JSContext* ctx, JSValueConst object, const char* symbol, JSValueConst function) {
  JSAtom atom = wellKnownSymbol(ctx, symbol);
  JS_DefinePropertyValue(ctx, object, atom, JS_DupValue(ctx, function), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, atom);
}

std::string interfaceLabel(const void* key) {
  const auto* b = static_cast<const Binding*>(key);
  return b && b->interface && b->interface->interfaceName ? b->interface->interfaceName : "";
}

// --- default iterator objects (WebIDL §3.7.10.1) -------------------------------------

// %Iterator%.prototype.next (WebIDL §3.7.10.1 steps 1-13; setlike / maplike
// iterate the live C++ collection by index).
JSValue iteratorNext(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*, int, void* opaque) {
  JSClassID id = 0;
  auto* data = JS_IsObject(thisValue) ? static_cast<IteratorData*>(JS_GetAnyOpaque(thisValue, &id)) : nullptr;
  if (!data || id != iteratorClass(ctx) || data->key != opaque)
    return JS_ThrowTypeError(ctx, "next() called on an object that is not an iterator of this interface");
  WrapperData* wd = wrapperDataOf(data->target);
  if (!wd || !wd->object) return iterResult(ctx, JS_UNDEFINED, true);
  ScriptWrappable& native = *wd->object;
  BindingCallScope scope(ctx);
  switch (data->mode) {
    case Mode::Step: {
      bool done = false;
      JSValue v = data->step(ctx, native, data->index, data->kind, &done);
      if (JS_IsException(v)) return v;
      if (done) {
        JS_FreeValue(ctx, v);
        return iterResult(ctx, JS_UNDEFINED, true);
      }
      ++data->index;
      return iterResult(ctx, v, false);
    }
    case Mode::Pair: {
      const auto* ops = static_cast<const PairIterableOps*>(static_cast<const Binding*>(data->key)->ops);
      if (data->index >= ops->count(native)) return iterResult(ctx, JS_UNDEFINED, true);
      JSValue k = JS_UNDEFINED, v = JS_UNDEFINED;
      if (!ops->pair(ctx, native, data->index, &k, &v)) return JS_EXCEPTION;
      ++data->index;
      if (data->kind == IterationKind::Keys) {
        JS_FreeValue(ctx, v);
        return iterResult(ctx, k, false);
      }
      if (data->kind == IterationKind::Values) {
        JS_FreeValue(ctx, k);
        return iterResult(ctx, v, false);
      }
      return iterResult(ctx, pairArray(ctx, k, v), false);
    }
    case Mode::Setlike: {
      const auto* ops = static_cast<const SetlikeOps*>(static_cast<const Binding*>(data->key)->ops);
      if (data->index >= ops->size(native)) return iterResult(ctx, JS_UNDEFINED, true);
      JSValue v = ops->entryAt(ctx, native, data->index);
      if (JS_IsException(v)) return v;
      ++data->index;
      if (data->kind == IterationKind::Entries) return iterResult(ctx, pairArray(ctx, JS_DupValue(ctx, v), v), false);
      return iterResult(ctx, v, false);
    }
    case Mode::Maplike: {
      const auto* ops = static_cast<const MaplikeOps*>(static_cast<const Binding*>(data->key)->ops);
      if (data->index >= ops->size(native)) return iterResult(ctx, JS_UNDEFINED, true);
      JSValue k = JS_UNDEFINED, v = JS_UNDEFINED;
      if (!ops->entryAt(ctx, native, data->index, &k, &v)) return JS_EXCEPTION;
      ++data->index;
      if (data->kind == IterationKind::Keys) {
        JS_FreeValue(ctx, v);
        return iterResult(ctx, k, false);
      }
      if (data->kind == IterationKind::Values) {
        JS_FreeValue(ctx, k);
        return iterResult(ctx, v, false);
      }
      return iterResult(ctx, pairArray(ctx, k, v), false);
    }
    case Mode::Async: break;  // async iterators have their own class
  }
  return JS_UNDEFINED;
}

// The iterator prototype object of one interface binding, created once per
// realm: [[Prototype]] %IteratorPrototype%, next(), @@toStringTag
// "<Interface> Iterator" (or "Set Iterator" / "Map Iterator").
JSValue iteratorPrototype(Realm& realm, const void* key, const std::string& tag) {
  Realm::State& st = realm.state();
  JSContext* ctx = st.ctx;
  auto it = st.internalPrototypes.find(key);
  if (it != st.internalPrototypes.end()) return JS_DupValue(ctx, it->second);
  JSValue proto = JS_NewObjectProto(ctx, st.intrinsic(Intrinsic::IteratorPrototype));
  if (JS_IsException(proto)) return proto;
  defineMethod(ctx, proto, "next",
               JS_NewCClosure(ctx, iteratorNext, "next", nullptr, 0, 0, const_cast<void*>(key)));
  defineToStringTag(ctx, proto, tag.c_str());
  st.internalPrototypes.emplace(key, JS_DupValue(ctx, proto));
  return proto;
}

JSValue newIterator(JSContext* ctx, JSValueConst target, IterationKind kind, Mode mode, IteratorStep step,
                    const void* key, const std::string& tag) {
  Realm* realm = realmFor(ctx);
  if (!realm) return JS_ThrowTypeError(ctx, "The realm is gone");
  JSValue proto = iteratorPrototype(*realm, key, tag);
  if (JS_IsException(proto)) return proto;
  JSValue it = JS_NewObjectProtoClass(ctx, proto, iteratorClass(ctx));
  JS_FreeValue(ctx, proto);
  if (JS_IsException(it)) return it;
  JS_SetOpaque(it, new IteratorData{JS_DupValue(ctx, target), 0, kind, mode, step, key});
  return it;
}

// entries / keys / values of an installed declaration (magic = kind).
JSValue iterateMethod(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*, int magic, void* opaque) {
  const auto* binding = static_cast<const Binding*>(opaque);
  if (!thisNative(ctx, thisValue, binding)) return JS_EXCEPTION;
  std::string tag = binding->mode == Mode::Setlike   ? "Set Iterator"
                    : binding->mode == Mode::Maplike ? "Map Iterator"
                                                     : interfaceLabel(binding) + " Iterator";
  return newIterator(ctx, thisValue, static_cast<IterationKind>(magic), binding->mode, nullptr, binding, tag);
}

// forEach (WebIDL §3.7.9.1 for pair iterators; §3.7.11-§3.7.12 for maplike
// and setlike): the callback gets (value, key, object); the collection is
// re-read after every call.
JSValue forEachMethod(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv, int, void* opaque) {
  const auto* binding = static_cast<const Binding*>(opaque);
  ScriptWrappable* native = thisNative(ctx, thisValue, binding);
  if (!native) return JS_EXCEPTION;
  JSValueConst callback = argc > 0 ? argv[0] : JS_UNDEFINED;
  JSValueConst thisArg = argc > 1 ? argv[1] : JS_UNDEFINED;
  if (!JS_IsFunction(ctx, callback))
    return JS_ThrowTypeError(ctx, "Failed to execute 'forEach': The callback provided as parameter 1 is not a function.");
  RefPtr<RefCountedBase> keep(dynamic_cast<RefCountedBase*>(native));
  for (uint32_t i = 0;; ++i) {
    JSValue key = JS_UNDEFINED, value = JS_UNDEFINED;
    if (binding->mode == Mode::Pair) {
      const auto* ops = static_cast<const PairIterableOps*>(binding->ops);
      if (i >= ops->count(*native)) break;
      if (!ops->pair(ctx, *native, i, &key, &value)) return JS_EXCEPTION;
    } else if (binding->mode == Mode::Setlike) {
      const auto* ops = static_cast<const SetlikeOps*>(binding->ops);
      if (i >= ops->size(*native)) break;
      value = ops->entryAt(ctx, *native, i);
      if (JS_IsException(value)) return value;
      key = JS_DupValue(ctx, value);
    } else {
      const auto* ops = static_cast<const MaplikeOps*>(binding->ops);
      if (i >= ops->size(*native)) break;
      if (!ops->entryAt(ctx, *native, i, &key, &value)) return JS_EXCEPTION;
    }
    JSValueConst args[3] = {value, key, thisValue};
    JSValue r = JS_Call(ctx, callback, thisArg, 3, args);
    JS_FreeValue(ctx, key);
    JS_FreeValue(ctx, value);
    if (JS_IsException(r)) return r;
    JS_FreeValue(ctx, r);
  }
  return JS_UNDEFINED;
}

// --- setlike / maplike methods (WebIDL §3.7.11-§3.7.12) -------------------------------

enum CollectionOp : int { kSize, kHas, kAdd, kDelete, kClear, kGet, kSet };

JSValue collectionMethod(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv, int magic,
                         void* opaque) {
  const auto* binding = static_cast<const Binding*>(opaque);
  ScriptWrappable* native = thisNative(ctx, thisValue, binding);
  if (!native) return JS_EXCEPTION;
  JSValueConst a0 = argc > 0 ? argv[0] : JS_UNDEFINED;
  JSValueConst a1 = argc > 1 ? argv[1] : JS_UNDEFINED;
  BindingCallScope scope(ctx);
  int r = 0;
  if (binding->mode == Mode::Setlike) {
    const auto* ops = static_cast<const SetlikeOps*>(binding->ops);
    switch (magic) {
      case kSize: return JS_NewFloat64(ctx, static_cast<double>(ops->size(*native)));
      case kHas: r = ops->has(ctx, *native, a0); break;
      case kAdd:
        if (ops->add(ctx, *native, a0) < 0) return JS_EXCEPTION;
        return JS_DupValue(ctx, thisValue);  // add() returns the set
      case kDelete: r = ops->remove(ctx, *native, a0); break;
      case kClear:
        if (ops->clear(ctx, *native) < 0) return JS_EXCEPTION;
        return JS_UNDEFINED;
      default: return JS_UNDEFINED;
    }
  } else {
    const auto* ops = static_cast<const MaplikeOps*>(binding->ops);
    switch (magic) {
      case kSize: return JS_NewFloat64(ctx, static_cast<double>(ops->size(*native)));
      case kGet: return ops->get(ctx, *native, a0);
      case kHas: r = ops->has(ctx, *native, a0); break;
      case kSet:
        if (ops->set(ctx, *native, a0, a1) < 0) return JS_EXCEPTION;
        return JS_DupValue(ctx, thisValue);  // set() returns the map
      case kDelete: r = ops->remove(ctx, *native, a0); break;
      case kClear:
        if (ops->clear(ctx, *native) < 0) return JS_EXCEPTION;
        return JS_UNDEFINED;
      default: return JS_UNDEFINED;
    }
  }
  if (r < 0) return JS_EXCEPTION;
  return JS_NewBool(ctx, r > 0);
}

JSValue closure(JSContext* ctx, JSCClosure* fn, const char* name, int length, int magic, const Binding* binding) {
  return JS_NewCClosure(ctx, fn, name, nullptr, length, magic, const_cast<Binding*>(binding));
}

// entries / keys / values / @@iterator / forEach shared by the three kinds.
void installIterationMethods(JSContext* ctx, JSValueConst prototype, const Binding* binding, bool keysAreValues,
                             IterationKind iteratorKind) {
  JSValue entries = closure(ctx, iterateMethod, "entries", 0, static_cast<int>(IterationKind::Entries), binding);
  JSValue values = closure(ctx, iterateMethod, "values", 0, static_cast<int>(IterationKind::Values), binding);
  JSValue keys = keysAreValues ? JS_DupValue(ctx, values)
                               : closure(ctx, iterateMethod, "keys", 0, static_cast<int>(IterationKind::Keys), binding);
  defineSymbolMethod(ctx, prototype, "iterator", iteratorKind == IterationKind::Entries ? entries : values);
  defineMethod(ctx, prototype, "entries", entries);
  defineMethod(ctx, prototype, "keys", keys);
  defineMethod(ctx, prototype, "values", values);
  defineMethod(ctx, prototype, "forEach", closure(ctx, forEachMethod, "forEach", 1, 0, binding));
}

void installSize(JSContext* ctx, JSValueConst prototype, const Binding* binding) {
  JSAtom atom = JS_NewAtom(ctx, "size");
  JSValue getter = JS_NewCClosure(ctx, collectionMethod, "get size", nullptr, 0, kSize, const_cast<Binding*>(binding));
  JS_DefinePropertyGetSet(ctx, prototype, atom, getter, JS_UNDEFINED, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, atom);
}

// --- async iterators (WebIDL §3.7.10.2) ------------------------------------------------

struct AsyncIteratorData {
  JSValue target;          // counted
  JSValue ongoingPromise;  // counted, or JS_UNDEFINED ("null")
  RefPtr<AsyncIteratorSource> source;
  bool finished = false;
  const void* key;
};

void asyncIteratorFinalizer(JSRuntime* rt, JSValueConst value) {
  JSClassID id = 0;
  auto* data = static_cast<AsyncIteratorData*>(JS_GetAnyOpaque(value, &id));
  if (!data) return;
  JS_FreeValueRT(rt, data->target);
  JS_FreeValueRT(rt, data->ongoingPromise);
  delete data;
}

void asyncIteratorMark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc) {
  JSClassID id = 0;
  if (auto* data = static_cast<AsyncIteratorData*>(JS_GetAnyOpaque(value, &id))) {
    JS_MarkValue(rt, data->target, markFunc);
    JS_MarkValue(rt, data->ongoingPromise, markFunc);
  }
}

JSClassID asyncIteratorClass(JSContext* ctx) {
  JSClassDef def{};
  def.class_name = "AsyncIterator";
  def.finalizer = asyncIteratorFinalizer;
  def.gc_mark = asyncIteratorMark;
  return internalClassId(JS_GetRuntime(ctx), &kAsyncIteratorClassKey, def);
}

AsyncIteratorData* asyncData(JSContext* ctx, JSValueConst value, const void* key) {
  JSClassID id = 0;
  auto* data = JS_IsObject(value) ? static_cast<AsyncIteratorData*>(JS_GetAnyOpaque(value, &id)) : nullptr;
  return data && id == asyncIteratorClass(ctx) && data->key == key ? data : nullptr;
}

JSValue rejectedWithTypeError(JSContext* ctx, const char* message) {
  JSValue error = JS_NewTypeError(ctx, "%s", message);
  JSValue promise = JS_NewSettledPromise(ctx, true, error);
  JS_FreeValue(ctx, error);
  return promise;
}

// Settles the capability [promise, resolve, reject] when `promise` (a
// web::Promise from the source) settles; `onValue` maps the C++ result.
void settleFrom(JSContext* ctx, RefPtr<Promise> promise, JSValueConst iterator, JSValue resolveFn, JSValue rejectFn,
                bool isReturn, JSValueConst returnValue) {
  Realm* realm = realmFor(ctx);
  if (!realm) {
    JS_FreeValue(ctx, resolveFn);
    JS_FreeValue(ctx, rejectFn);
    return;
  }
  // A source without a promise ends the iteration (never a pending forever).
  if (!promise) promise = Promise::resolved(PromiseValue(PromiseNull{}));
  ScriptValue it = copyValue(ctx, iterator), resolve = adopt(ctx, resolveFn), reject = adopt(ctx, rejectFn);
  ScriptValue retValue = copyValue(ctx, returnValue);
  Realm* r = realm;
  uint64_t serial = realm->serial();
  promise->then([r, serial, it, resolve, reject, isReturn, retValue](Promise& p) {
    Realm* live = liveRealm(r, serial);
    if (!live) return;
    JSContext* c = context(*live);
    JSClassID id = 0;
    auto* data = static_cast<AsyncIteratorData*>(JS_GetAnyOpaque(raw(it), &id));
    if (data && id != asyncIteratorClass(c)) data = nullptr;
    JSValue arg;
    bool fulfil = p.state() == Promise::State::Fulfilled;
    if (data) {  // fulfillSteps / rejectSteps step 1: the ongoing promise is null again
      JS_FreeValue(c, data->ongoingPromise);
      data->ongoingPromise = JS_UNDEFINED;
    }
    if (fulfil) {
      if (isReturn) {
        arg = iterResult(c, dupSlot(c, retValue.slot()), true);
      } else if (std::holds_alternative<PromiseNull>(p.value())) {
        if (data) data->finished = true;  // end of iteration
        arg = iterResult(c, JS_UNDEFINED, true);
      } else {
        arg = iterResult(c, toJS(*live, p.value()), false);
      }
    } else {
      if (data) data->finished = true;
      arg = rejectionToJS(c, p.rejection());
    }
    JSValue fn = dupSlot(c, (fulfil ? resolve : reject).slot());
    JSValue result = JS_Call(c, fn, JS_UNDEFINED, 1, &arg);
    JS_FreeValue(c, result);
    JS_FreeValue(c, fn);
    JS_FreeValue(c, arg);
  });
}

// The "next steps" / "return steps" of §3.7.10.2, run now or as the
// reaction to the ongoing promise (data[0] = the iterator, data[1] = the
// return value, magic = 1 for return).
JSValue asyncSteps(JSContext* ctx, JSValueConst, int, JSValueConst*, int magic, JSValueConst* fnData) {
  JSValueConst iterator = fnData[0];
  JSClassID id = 0;
  auto* data = static_cast<AsyncIteratorData*>(JS_GetAnyOpaque(iterator, &id));
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) return promise;
  bool isReturn = magic == 1;
  if (!data || id != asyncIteratorClass(ctx) || data->finished || !data->source) {
    // next: {undefined, done}; return: {value, done}.
    JSValue result = iterResult(ctx, isReturn ? JS_DupValue(ctx, fnData[1]) : JS_UNDEFINED, true);
    JSValue r = JS_Call(ctx, funcs[0], JS_UNDEFINED, 1, &result);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, funcs[0]);
    JS_FreeValue(ctx, funcs[1]);
    return promise;
  }
  RefPtr<Promise> next;
  if (isReturn) {
    data->finished = true;
    JSValueSlot value;
    setSlot(value, ctx, fnData[1]);
    next = data->source->returnSteps(std::move(value));
  } else {
    next = data->source->next();
  }
  settleFrom(ctx, std::move(next), iterator, funcs[0], funcs[1], isReturn, fnData[1]);
  return promise;
}

// %AsyncIteratorPrototype%.next / .return of an interface (magic 0 / 1).
JSValue asyncIteratorMethod(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv, int magic,
                            void* opaque) {
  AsyncIteratorData* data = asyncData(ctx, thisValue, opaque);
  if (!data)
    return rejectedWithTypeError(ctx, "The object is not an asynchronous iterator of this interface.");
  JSValueConst value = argc > 0 ? argv[0] : JS_UNDEFINED;
  JSValueConst fnData[2] = {thisValue, value};
  JSValue steps = JS_NewCFunctionData(ctx, asyncSteps, 0, magic, 2, fnData);
  JSValue ongoing;
  if (!JS_IsUndefined(data->ongoingPromise)) {
    // Steps 8 (next) / 6 (return): chain after the ongoing promise.
    ongoing = JS_PromiseThen(ctx, data->ongoingPromise, steps, steps);
  } else {
    ongoing = JS_Call(ctx, steps, JS_UNDEFINED, 0, nullptr);
  }
  JS_FreeValue(ctx, steps);
  if (JS_IsException(ongoing)) return ongoing;
  if (magic == 0) {
    JS_FreeValue(ctx, data->ongoingPromise);
    data->ongoingPromise = JS_DupValue(ctx, ongoing);
    return ongoing;
  }
  // return(): the ongoing promise becomes the return chain; the result is
  // {value, done: true} once it fulfils (§3.7.10.2 return steps 8-9).
  JS_FreeValue(ctx, data->ongoingPromise);
  data->ongoingPromise = JS_DupValue(ctx, ongoing);
  return ongoing;
}

JSValue asyncIterateMethod(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv, int, void* opaque) {
  const auto* binding = static_cast<const Binding*>(opaque);
  ScriptWrappable* native = thisNative(ctx, thisValue, binding);
  if (!native) return JS_EXCEPTION;
  Realm* realm = realmFor(ctx);
  if (!realm) return JS_ThrowTypeError(ctx, "The realm is gone");
  BindingCallScope scope(ctx);
  ExceptionState es;
  const auto* ops = static_cast<const AsyncIterableOps*>(binding->ops);
  RefPtr<AsyncIteratorSource> source = ops->create(ctx, *native, argc, argv, es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  Realm::State& st = realm->state();
  JSValue proto;
  if (auto it = st.internalPrototypes.find(binding); it != st.internalPrototypes.end()) {
    proto = JS_DupValue(ctx, it->second);
  } else {
    proto = JS_NewObjectProto(ctx, st.intrinsic(Intrinsic::AsyncIteratorPrototype));
    if (JS_IsException(proto)) return proto;
    defineMethod(ctx, proto, "next",
                 JS_NewCClosure(ctx, asyncIteratorMethod, "next", nullptr, 0, 0, const_cast<Binding*>(binding)));
    if (ops->hasReturn)
      defineMethod(ctx, proto, "return",
                   JS_NewCClosure(ctx, asyncIteratorMethod, "return", nullptr, 1, 1, const_cast<Binding*>(binding)));
    defineToStringTag(ctx, proto, (interfaceLabel(binding) + " AsyncIterator").c_str());
    st.internalPrototypes.emplace(binding, JS_DupValue(ctx, proto));
  }
  JSValue it = JS_NewObjectProtoClass(ctx, proto, asyncIteratorClass(ctx));
  JS_FreeValue(ctx, proto);
  if (JS_IsException(it)) return it;
  JS_SetOpaque(it, new AsyncIteratorData{JS_DupValue(ctx, thisValue), JS_UNDEFINED, std::move(source), false, binding});
  return it;
}

}  // namespace

// --- public entry points ----------------------------------------------------------------

JSValue createIterator(JSContext* ctx, JSValueConst thisWrapper, IterationKind kind, IteratorStep step) {
  WrapperData* data = wrapperDataOf(thisWrapper);
  if (!data || !step) return JS_ThrowTypeError(ctx, "Illegal invocation");
  // One iterator prototype per interface (keyed by its WrapperTypeInfo's
  // binding record, distinct from every ops-keyed binding).
  const Binding* binding = bindingFor(Mode::Step, data->type, data->type);
  return newIterator(ctx, thisWrapper, kind, Mode::Step, step, binding,
                     std::string(data->type->interfaceName ? data->type->interfaceName : "") + " Iterator");
}

void installValueIterable(Realm& realm, JSValueConst prototype) {
  JSContext* ctx = context(realm);
  // %Array.prototype% itself (not globalThis.Array, which script may replace).
  JSValue array = JS_NewArray(ctx);
  JSValue proto = JS_GetPrototype(ctx, array);
  for (const char* name : {"entries", "keys", "forEach"})
    defineMethod(ctx, prototype, name, JS_GetPropertyStr(ctx, proto, name));
  defineMethod(ctx, prototype, "values", JS_DupValue(ctx, realm.state().intrinsic(Intrinsic::ArrayValues)));
  defineSymbolMethod(ctx, prototype, "iterator", realm.state().intrinsic(Intrinsic::ArrayValues));
  JS_FreeValue(ctx, proto);
  JS_FreeValue(ctx, array);
}

void installPairIterable(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface,
                         const PairIterableOps& ops) {
  installIterationMethods(context(realm), prototype, bindingFor(Mode::Pair, &ops, &interface), false,
                          IterationKind::Entries);
}

void installSetlike(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface, const SetlikeOps& ops) {
  JSContext* ctx = context(realm);
  const Binding* binding = bindingFor(Mode::Setlike, &ops, &interface);
  installSize(ctx, prototype, binding);
  installIterationMethods(ctx, prototype, binding, true, IterationKind::Values);
  defineMethod(ctx, prototype, "has", closure(ctx, collectionMethod, "has", 1, kHas, binding));
  if (ops.add) defineMethod(ctx, prototype, "add", closure(ctx, collectionMethod, "add", 1, kAdd, binding));
  if (ops.remove) defineMethod(ctx, prototype, "delete", closure(ctx, collectionMethod, "delete", 1, kDelete, binding));
  if (ops.clear) defineMethod(ctx, prototype, "clear", closure(ctx, collectionMethod, "clear", 0, kClear, binding));
}

void installMaplike(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface, const MaplikeOps& ops) {
  JSContext* ctx = context(realm);
  const Binding* binding = bindingFor(Mode::Maplike, &ops, &interface);
  installSize(ctx, prototype, binding);
  installIterationMethods(ctx, prototype, binding, false, IterationKind::Entries);
  defineMethod(ctx, prototype, "get", closure(ctx, collectionMethod, "get", 1, kGet, binding));
  defineMethod(ctx, prototype, "has", closure(ctx, collectionMethod, "has", 1, kHas, binding));
  if (ops.set) defineMethod(ctx, prototype, "set", closure(ctx, collectionMethod, "set", 2, kSet, binding));
  if (ops.remove) defineMethod(ctx, prototype, "delete", closure(ctx, collectionMethod, "delete", 1, kDelete, binding));
  if (ops.clear) defineMethod(ctx, prototype, "clear", closure(ctx, collectionMethod, "clear", 0, kClear, binding));
}

void installAsyncIterable(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface,
                          const AsyncIterableOps& ops) {
  JSContext* ctx = context(realm);
  const Binding* binding = bindingFor(Mode::Async, &ops, &interface);
  // WebIDL §3.7.10.3: @@asyncIterator and values are the same function.
  JSValue values = closure(ctx, asyncIterateMethod, "values", 0, 0, binding);
  defineSymbolMethod(ctx, prototype, "asyncIterator", values);
  defineMethod(ctx, prototype, "values", values);
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
