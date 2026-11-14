// js::Realm creation, roots and the execution-context stack
// (docs/design/js.md §2 and §7, ARCHITECTURE.md §6.3, §6.9).
// Owner: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/realm.h"

#include <cmath>
#include <unordered_map>
#include <vector>

#include "base/assert.h"
#include "base/event_loop.h"
#include "base/time.h"
#include "dom/document.h"
#include "dom/execution_context.h"
#include "js/bootstrap/bootstrap.h"
#include "js/gc.h"
#include "js/intl/intl.h"
#include "js/quickjs_interop.h"
#include "js/runtime.h"
#include "js/script/module_map.h"
#include "js/state.h"
#include "js/wrapper.h"

namespace web::js {

JSValue createWindowProperties(Realm& realm, JSValueConst windowPrototype);  // window_properties.cpp

namespace {

InterfaceInstaller g_installer = nullptr;
std::vector<Realm*> g_scopeStack;  // host execution-context stack (js.md §7)
uint64_t g_nextSerial = 1;

std::unordered_map<const dom::Document*, Realm*>& documentRealms() {
  static auto* map = new std::unordered_map<const dom::Document*, Realm*>();
  return *map;
}

std::unordered_map<const dom::ExecutionContext*, Realm*>& contextRealms() {
  static auto* map = new std::unordered_map<const dom::ExecutionContext*, Realm*>();
  return *map;
}

// Every constructed, not yet destroyed Realm with its serial: WrapperData
// keeps raw realm pointers, which outlive destroyed realms.
std::unordered_map<const Realm*, uint64_t>& liveRealms() {
  static auto* map = new std::unordered_map<const Realm*, uint64_t>();
  return *map;
}

// Placeholder global types used before the generated registry provides real
// ones (js.md §2 step 2 uses "whatever prototypes the registry installed").
constexpr WrapperTypeInfo kEventTargetPlaceholder{.interfaceName = "EventTarget",
                                                  .exposureMask = kExposedWindow | kExposedDedicatedWorker};
constexpr WrapperTypeInfo kWindowPlaceholder{
    .interfaceName = "Window", .parent = &kEventTargetPlaceholder, .exposureMask = kExposedWindow, .isGlobal = true};
constexpr WrapperTypeInfo kWorkerGlobalScopePlaceholder{.interfaceName = "WorkerGlobalScope",
                                                        .parent = &kEventTargetPlaceholder,
                                                        .exposureMask = kExposedDedicatedWorker,
                                                        .isGlobal = true};
constexpr WrapperTypeInfo kDedicatedWorkerGlobalScopePlaceholder{.interfaceName = "DedicatedWorkerGlobalScope",
                                                                 .parent = &kWorkerGlobalScopePlaceholder,
                                                                 .exposureMask = kExposedDedicatedWorker,
                                                                 .isGlobal = true};

// js.md §2 step 5: `Date` reads the EventLoop's virtual wall clock. The
// wrapper forwards new.target (ECMA-262 §21.4.2.1), so subclassing works.
JSValue virtualDateConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  Realm* realm = realmFor(ctx);
  if (!realm) return JS_ThrowTypeError(ctx, "Date: the realm is gone");
  JSValueConst original = realm->state().originalDate;
  JSValue now = JS_NewFloat64(ctx, realm->runtime().wallClockMs());
  JSValue result;
  if (JS_IsUndefined(newTarget)) {
    // Step 1: called as a function, return ToDateString(now).
    JSValue date = JS_CallConstructor(ctx, original, 1, &now);
    result = JS_IsException(date) ? date : JS_ToString(ctx, date);
    JS_FreeValue(ctx, date);
  } else if (argc == 0) {
    result = JS_CallConstructor2(ctx, original, newTarget, 1, &now);
  } else {
    result = JS_CallConstructor2(ctx, original, newTarget, argc, argv);
  }
  JS_FreeValue(ctx, now);
  return result;
}

JSValue virtualDateNow(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  Realm* realm = realmFor(ctx);
  double ms = realm ? realm->runtime().wallClockMs() : wallClockNow();
  return JS_NewFloat64(ctx, std::floor(ms));  // ECMA-262 §21.4.3.1: an integral time value
}

void installVirtualDate(Realm& realm, JSContext* ctx, JSValueConst global) {
  Realm::State& st = realm.state();
  st.originalDate = JS_GetPropertyStr(ctx, global, "Date");
  JSValue proto = JS_GetPropertyStr(ctx, st.originalDate, "prototype");
  JSValue date = JS_NewCFunction2(ctx, virtualDateConstructor, "Date", 7, JS_CFUNC_constructor_or_func, 0);
  JS_DefinePropertyValueStr(ctx, date, "prototype", JS_DupValue(ctx, proto), 0);
  JS_DefinePropertyValueStr(ctx, proto, "constructor", JS_DupValue(ctx, date),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  for (const char* name : {"parse", "UTC"})
    JS_DefinePropertyValueStr(ctx, date, name, JS_GetPropertyStr(ctx, st.originalDate, name),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, date, "now", JS_NewCFunction2(ctx, virtualDateNow, "now", 0, JS_CFUNC_generic, 0),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, global, "Date", date, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, proto);
}

// --deterministic: Math.random from xorshift128+ (Vigna 2014, the generator
// V8 uses) with a fixed seed per realm, so every run repeats.
JSValue deterministicRandom(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  Realm* realm = realmFor(ctx);
  if (!realm) return JS_NewFloat64(ctx, 0);
  uint64_t* st = realm->state().randomState;
  uint64_t s1 = st[0];
  const uint64_t s0 = st[1];
  st[0] = s0;
  s1 ^= s1 << 23;
  st[1] = s1 ^ s0 ^ (s1 >> 17) ^ (s0 >> 26);
  uint64_t bits = st[1] + s0;
  return JS_NewFloat64(ctx, static_cast<double>(bits >> 11) * (1.0 / 9007199254740992.0));  // [0, 1)
}

void installDeterministicRandom(Realm& realm, JSContext* ctx, JSValueConst global, uint64_t index) {
  // splitmix64 of a fixed constant and the realm's creation index.
  uint64_t z = 0x853c49e6748fea9bull + index * 0x9e3779b97f4a7c15ull;
  for (uint64_t& word : realm.state().randomState) {
    z += 0x9e3779b97f4a7c15ull;
    uint64_t x = z;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    word = x ^ (x >> 31);
  }
  JSValue math = JS_GetPropertyStr(ctx, global, "Math");
  JS_DefinePropertyValueStr(ctx, math, "random",
                            JS_NewCFunction2(ctx, deterministicRandom, "random", 0, JS_CFUNC_generic, 0),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, math);
}

JSValue getPath(JSContext* ctx, JSValueConst root, const char* a, const char* b = nullptr) {
  JSValue v = JS_GetPropertyStr(ctx, root, a);
  if (!b || JS_IsException(v)) return v;
  JSValue w = JS_GetPropertyStr(ctx, v, b);
  JS_FreeValue(ctx, v);
  return w;
}

JSValue getterOf(JSContext* ctx, JSValueConst object, const char* name) {
  JSAtom atom = JS_NewAtom(ctx, name);
  JSPropertyDescriptor desc;
  JSValue getter = JS_UNDEFINED;
  if (JS_GetOwnProperty(ctx, &desc, object, atom) > 0) {
    getter = desc.getter;
    JS_FreeValue(ctx, desc.value);
    JS_FreeValue(ctx, desc.setter);
  }
  JS_FreeAtom(ctx, atom);
  return getter;
}

// The intrinsics HTML §2.7 and the exotic layers use (state.h), captured
// before any script can replace the globals.
void captureIntrinsics(Realm::State& st, JSContext* ctx, JSValueConst g) {
  auto set = [&](Intrinsic i, JSValue v) {
    if (JS_IsException(v)) {
      JS_FreeValue(ctx, JS_GetException(ctx));
      v = JS_UNDEFINED;
    }
    st.intrinsics[static_cast<size_t>(i)] = v;
  };
  for (JSValue& v : st.intrinsics) v = JS_UNDEFINED;
  set(Intrinsic::MapCtor, JS_GetPropertyStr(ctx, g, "Map"));
  set(Intrinsic::SetCtor, JS_GetPropertyStr(ctx, g, "Set"));
  set(Intrinsic::ObjectCtor, JS_GetPropertyStr(ctx, g, "Object"));
  JSValue mapProto = getPath(ctx, g, "Map", "prototype");
  set(Intrinsic::MapForEach, JS_GetPropertyStr(ctx, mapProto, "forEach"));
  set(Intrinsic::MapSet, JS_GetPropertyStr(ctx, mapProto, "set"));
  JS_FreeValue(ctx, mapProto);
  JSValue setProto = getPath(ctx, g, "Set", "prototype");
  set(Intrinsic::SetForEach, JS_GetPropertyStr(ctx, setProto, "forEach"));
  set(Intrinsic::SetAdd, JS_GetPropertyStr(ctx, setProto, "add"));
  JS_FreeValue(ctx, setProto);
  JSValue dateProto = getPath(ctx, g, "Date", "prototype");
  set(Intrinsic::DateGetTime, JS_GetPropertyStr(ctx, dateProto, "getTime"));
  JS_FreeValue(ctx, dateProto);
  set(Intrinsic::RegExpCtor, JS_GetPropertyStr(ctx, g, "RegExp"));
  JSValue regexpProto = JS_GetPropertyStr(ctx, st.intrinsic(Intrinsic::RegExpCtor), "prototype");
  set(Intrinsic::RegExpSourceGetter, getterOf(ctx, regexpProto, "source"));
  set(Intrinsic::RegExpFlagsGetter, getterOf(ctx, regexpProto, "flags"));
  JS_FreeValue(ctx, regexpProto);
  set(Intrinsic::BigIntCtor, JS_GetPropertyStr(ctx, g, "BigInt"));
  set(Intrinsic::BooleanValueOf, getPath(ctx, g, "Boolean", "prototype"));
  set(Intrinsic::NumberValueOf, getPath(ctx, g, "Number", "prototype"));
  set(Intrinsic::StringValueOf, getPath(ctx, g, "String", "prototype"));
  set(Intrinsic::BigIntValueOf, getPath(ctx, g, "BigInt", "prototype"));
  for (Intrinsic i : {Intrinsic::BooleanValueOf, Intrinsic::NumberValueOf, Intrinsic::StringValueOf,
                      Intrinsic::BigIntValueOf}) {
    JSValue proto = st.intrinsics[static_cast<size_t>(i)];
    st.intrinsics[static_cast<size_t>(i)] = JS_UNDEFINED;
    set(i, JS_GetPropertyStr(ctx, proto, "valueOf"));
    JS_FreeValue(ctx, proto);
  }
  set(Intrinsic::ArrayBufferCtor, JS_GetPropertyStr(ctx, g, "ArrayBuffer"));
  JSValue abProto = JS_GetPropertyStr(ctx, st.intrinsic(Intrinsic::ArrayBufferCtor), "prototype");
  set(Intrinsic::ArrayBufferResizable, getterOf(ctx, abProto, "resizable"));
  set(Intrinsic::ArrayBufferMaxByteLength, getterOf(ctx, abProto, "maxByteLength"));
  JS_FreeValue(ctx, abProto);
  set(Intrinsic::DataViewCtor, JS_GetPropertyStr(ctx, g, "DataView"));
  JSValue dataViewProto = JS_GetPropertyStr(ctx, st.intrinsic(Intrinsic::DataViewCtor), "prototype");
  set(Intrinsic::DataViewBufferGetter, getterOf(ctx, dataViewProto, "buffer"));
  set(Intrinsic::DataViewByteOffsetGetter, getterOf(ctx, dataViewProto, "byteOffset"));
  set(Intrinsic::DataViewByteLengthGetter, getterOf(ctx, dataViewProto, "byteLength"));
  JS_FreeValue(ctx, dataViewProto);
  set(Intrinsic::ReflectSet, getPath(ctx, g, "Reflect", "set"));
  set(Intrinsic::ObjectPrototype, getPath(ctx, g, "Object", "prototype"));
  JSValue arrayProto = getPath(ctx, g, "Array", "prototype");
  set(Intrinsic::ArrayValues, JS_GetPropertyStr(ctx, arrayProto, "values"));
  JS_FreeValue(ctx, arrayProto);
  // %IteratorPrototype% = Object.getPrototypeOf(%ArrayIteratorPrototype%);
  // %AsyncIteratorPrototype% from an async generator function's prototype chain.
  const char kIter[] = "Object.getPrototypeOf(Object.getPrototypeOf([][Symbol.iterator]()))";
  set(Intrinsic::IteratorPrototype, JS_Eval(ctx, kIter, sizeof(kIter) - 1, "<intrinsics>", JS_EVAL_TYPE_GLOBAL));
  const char kAsync[] = "Object.getPrototypeOf(Object.getPrototypeOf(async function*(){}).prototype)";
  set(Intrinsic::AsyncIteratorPrototype,
      JS_Eval(ctx, kAsync, sizeof(kAsync) - 1, "<intrinsics>", JS_EVAL_TYPE_GLOBAL));
  const char* errors[] = {"Error", "EvalError", "RangeError", "ReferenceError", "SyntaxError", "TypeError", "URIError"};
  for (int i = 0; i < 7; ++i)
    set(static_cast<Intrinsic>(static_cast<int>(Intrinsic::Error) + i), JS_GetPropertyStr(ctx, g, errors[i]));
}

// ECMA-262 §6.1.5.1 well-known symbols, captured once per runtime before
// any script could replace globalThis.Symbol (bindings look up @@iterator,
// @@asyncIterator, @@toStringTag and @@unscopables through the cache).
constexpr const char* kWellKnownSymbols[] = {"asyncIterator", "hasInstance", "isConcatSpreadable", "iterator",
                                             "match",         "matchAll",    "replace",            "search",
                                             "species",       "split",       "toPrimitive",        "toStringTag",
                                             "unscopables"};

void captureWellKnownSymbols(Runtime& runtime, JSContext* ctx, JSValueConst g) {
  auto& cache = runtime.state().wellKnownSymbols;
  if (!cache.empty()) return;
  JSValue symbol = JS_GetPropertyStr(ctx, g, "Symbol");
  for (const char* name : kWellKnownSymbols) {
    JSValue value = JS_GetPropertyStr(ctx, symbol, name);
    if (JS_IsSymbol(value)) cache.emplace(name, JS_ValueToAtom(ctx, value));
    JS_FreeValue(ctx, value);
  }
  JS_FreeValue(ctx, symbol);
}

// Built-in class ids read from live instances (structured clone needs to
// recognise primitive wrapper objects; QuickJS has no public class enum).
void detectBuiltinClasses(Runtime& runtime, JSContext* ctx) {
  Runtime::State& s = runtime.state();
  if (s.plainObjectClass) return;
  JSValue plain = JS_NewObject(ctx);
  s.plainObjectClass = JS_GetClassID(plain);
  JS_FreeValue(ctx, plain);
  const char kWrappers[] = "[Object(false), Object(0), Object(''), Object(0n), Object(Symbol())]";
  JSValue list = JS_Eval(ctx, kWrappers, sizeof(kWrappers) - 1, "<intrinsics>", JS_EVAL_TYPE_GLOBAL);
  JSClassID* targets[] = {&s.booleanClass, &s.numberClass, &s.stringClass, &s.bigIntClass, &s.symbolClass};
  for (uint32_t i = 0; i < 5 && JS_IsObject(list); ++i) {
    JSValue item = JS_GetPropertyUint32(ctx, list, i);
    *targets[i] = JS_GetClassID(item);
    JS_FreeValue(ctx, item);
  }
  if (JS_IsException(list)) JS_FreeValue(ctx, JS_GetException(ctx));
  JS_FreeValue(ctx, list);
}

JSAtom globalMarker(Runtime& runtime, JSContext* ctx) {
  Runtime::State& s = runtime.state();
  if (!s.globalMarkerAtom) {
    JSValue symbol = JS_NewPrivateSymbol(ctx, "realm global");
    s.globalMarkerAtom = JS_ValueToAtom(ctx, symbol);
    JS_FreeValue(ctx, symbol);
  }
  return s.globalMarkerAtom;
}

void freeRealmValues(Realm::State& st) {
  JSContext* ctx = st.ctx;
  for (JSValue v : st.roots) JS_FreeValue(ctx, v);
  st.roots.clear();
  for (auto& entry : st.crossOriginProxies) JS_FreeValue(ctx, entry.second.second);
  st.crossOriginProxies.clear();
  for (auto& entry : st.crossOriginLocations) JS_FreeValue(ctx, entry.second.second);
  st.crossOriginLocations.clear();
  auto& listed = st.runtime->state().interfacePrototypes;
  for (auto& entry : st.prototypes) {
    listed.erase(JS_VALUE_GET_PTR(entry.second));
    JS_FreeValue(ctx, entry.second);
  }
  st.prototypes.clear();
  for (auto& entry : st.internalPrototypes) JS_FreeValue(ctx, entry.second);
  st.internalPrototypes.clear();
  for (JSValue& v : st.intrinsics) {
    JS_FreeValue(ctx, v);
    v = JS_UNDEFINED;
  }
  JS_FreeValue(ctx, st.windowProperties);
  st.windowProperties = JS_UNDEFINED;
  JS_FreeValue(ctx, st.originalDate);
  st.originalDate = JS_UNDEFINED;
  JS_FreeValue(ctx, st.global);
  st.global = JS_UNDEFINED;
  if (st.moduleMap) st.moduleMap->clear();
}

}  // namespace

Realm* liveRealm(Realm* realm, uint64_t serial) {
  if (!realm) return nullptr;
  auto& live = liveRealms();
  auto it = live.find(realm);
  if (it == live.end() || it->second != serial) return nullptr;
  return realm->isAlive() ? realm : nullptr;
}

// Only plain objects are probed: a lookup on an exotic or Proxy object
// could run hooks or script.
bool isRealmGlobalObject(JSContext* ctx, JSValueConst value) {
  Runtime* runtime = runtimeFor(ctx);
  if (!JS_IsObject(value) || !runtime || runtime->isShutdown()) return false;
  const Runtime::State& s = runtime->state();
  if (!s.globalMarkerAtom || JS_GetClassID(value) != s.plainObjectClass) return false;
  return JS_GetOwnProperty(ctx, nullptr, value, s.globalMarkerAtom) > 0;
}

Realm* realmForExecutionContextInternal(const dom::ExecutionContext* context) {
  auto& map = contextRealms();
  auto it = map.find(context);
  return it == map.end() ? nullptr : it->second;
}

// Releases everything the realm holds; the context itself is freed by the
// Runtime (contexts outlive their Realm objects until shutdown, because
// pending QuickJS jobs keep raw context pointers).
void detachRealmForShutdown(Realm& realm) {
  Realm::State& st = realm.state();
  if (st.detached) return;
  clearActiveList(*st.runtime, &realm);
  clearPrototypeCache(*st.runtime);
  releaseBootstrapState(realm);
  freeRealmValues(st);
  st.detached = true;
  JS_SetContextOpaque(st.ctx, nullptr);
  JS_FreeContext(st.ctx);
  if (st.document) {
    auto& map = documentRealms();
    auto it = map.find(st.document);
    if (it != map.end() && it->second == &realm) map.erase(it);
  }
  auto& contexts = contextRealms();
  auto it = contexts.find(st.context);
  if (it != contexts.end() && it->second == &realm) contexts.erase(it);
}

Realm::Realm(Runtime& runtime, GlobalKind kind, ScriptWrappable& globalObject, const WrapperTypeInfo& globalType,
             dom::ExecutionContext& context)
    : state_(std::make_unique<State>()) {
  state_->runtime = &runtime;
  state_->kind = kind;
  state_->globalObject = &globalObject;
  state_->globalType = &globalType;
  state_->context = &context;
  create(globalType);
}

Realm::Realm(Runtime& runtime, GlobalKind kind, ScriptWrappable& globalObject, dom::ExecutionContext& context)
    : state_(std::make_unique<State>()) {
  const WrapperTypeInfo* type = wrapperTypeInfoFor(globalObject);
  if (!type)
    type = kind == GlobalKind::Window ? &kWindowPlaceholder : &kDedicatedWorkerGlobalScopePlaceholder;
  state_->runtime = &runtime;
  state_->kind = kind;
  state_->globalObject = &globalObject;
  state_->globalType = type;
  state_->context = &context;
  create(*type);
}

void Realm::create(const WrapperTypeInfo& globalType) {
  State& st = *state_;
  Runtime& runtime = *st.runtime;
  CHECK_MSG(!runtime.isShutdown(), "js::Realm created on a shut-down Runtime");
  double start = monotonicNow();
  st.serial = g_nextSerial++;
  liveRealms()[this] = st.serial;
  uint64_t index = runtime.state().nextRealmSerial++;

  // Step 1: raw context plus the explicit intrinsic list. Not
  // JS_AddPerformance (it reads the real clock), not QuickJS's DOMException
  // (exceptions.cpp provides the interface), not AToB (the generated
  // WindowOrWorkerGlobalScope binding provides forgiving-base64 atob/btoa).
  JSContext* ctx = JS_NewContextRaw(runtime.rawRuntime());
  CHECK_MSG(ctx, "JS_NewContextRaw failed");
  bool ok = JS_AddIntrinsicBaseObjects(ctx) == 0 && JS_AddIntrinsicDate(ctx) == 0 && JS_AddIntrinsicEval(ctx) == 0;
  JS_AddIntrinsicRegExpCompiler(ctx);
  ok = ok && JS_AddIntrinsicRegExp(ctx) == 0 && JS_AddIntrinsicJSON(ctx) == 0 && JS_AddIntrinsicProxy(ctx) == 0 &&
       JS_AddIntrinsicMapSet(ctx) == 0 && JS_AddIntrinsicTypedArrays(ctx) == 0 && JS_AddIntrinsicPromise(ctx) == 0 &&
       JS_AddIntrinsicBigInt(ctx) == 0 && JS_AddIntrinsicWeakRef(ctx) == 0;
  CHECK_MSG(ok, "QuickJS intrinsics failed to install");
  runtime.registerContext(ctx);  // the Runtime frees the original reference at shutdown
  st.ctx = JS_DupContext(ctx);
  JS_SetContextOpaque(ctx, this);
  st.global = JS_GetGlobalObject(ctx);
  JS_DefinePropertyValue(ctx, st.global, globalMarker(runtime, ctx), JS_TRUE, 0);
  st.document = st.context->responsibleDocument();
  st.moduleMap = std::make_unique<ModuleMap>(*this);
  captureWellKnownSymbols(runtime, ctx, st.global);
  captureIntrinsics(st, ctx, st.global);
  detectBuiltinClasses(runtime, ctx);

  // Step 4: global -> Realm (before the registry runs, which may consult it).
  runtime.registerRealm(*this, JS_VALUE_GET_PTR(st.global));
  if (st.document) documentRealms()[st.document] = this;
  contextRealms()[st.context] = this;

  // QuickJS's built-in queueMicrotask would make the generated WindowOrWorkerGlobalScope.queueMicrotask abort in
  // JS_DefineAutoInitProperty ("property already exists"): drop it first, the registry installs the WebIDL one.
  {
    JSAtom qm = JS_NewAtom(ctx, "queueMicrotask");
    JS_DeleteProperty(ctx, st.global, qm, 0);
    JS_FreeAtom(ctx, qm);
  }

  // Step 3: every exposed interface, eagerly.
  if (g_installer) g_installer(*this);

  // Step 2: the global's prototype chain (the global itself stays a plain
  // JS_CLASS_OBJECT without WrapperData, ARCHITECTURE.md §6.3): global ->
  // WindowProperties (named properties object, HTML §7.2.3.4) ->
  // Window.prototype -> EventTarget.prototype -> Object.prototype.
  JSValue globalProto = prototypeFor(*this, globalType);
  if (st.kind == GlobalKind::Window) {
    st.windowProperties = createWindowProperties(*this, globalProto);
    JS_SetPrototype(ctx, st.global, st.windowProperties);
  } else {
    JS_SetPrototype(ctx, st.global, globalProto);
  }
  JS_FreeValue(ctx, globalProto);
  // [Global] members and the [LegacyUnforgeable] window, document,
  // location, top: own properties of the global (base interface first).
  {
    const WrapperTypeInfo* chain[32];
    int n = 0;
    for (const WrapperTypeInfo* t = &globalType; t && n < 32; t = t->parent) chain[n++] = t;
    while (n-- > 0) {
      if (chain[n]->installUnforgeable) chain[n]->installUnforgeable(*this, st.global);
    }
  }

  // Step 5: virtual-clock Date; deterministic Math.random; no
  // SharedArrayBuffer (never cross-origin isolated). Chrome parity over the
  // design text ("in Window realms"): Chrome hides it from every global of a
  // non-isolated agent cluster, dedicated workers included.
  installVirtualDate(*this, ctx, st.global);
  if (runtime.isDeterministic()) installDeterministicRandom(*this, ctx, st.global, index);
  // ECMA-402 Intl and the locale-sensitive built-ins (js-intl).
  installIntl(*this);
  JSAtom sab = JS_NewAtom(ctx, "SharedArrayBuffer");
  JS_DeleteProperty(ctx, st.global, sab, 0);
  JS_FreeAtom(ctx, sab);

  // Wave-0 bootstrap globals for the names the registry did not define.
  installBootstrapGlobals(*this);
  runtime.setLastRealmCreationSeconds(monotonicNow() - start);
}

Realm::~Realm() {
  State& st = *state_;
  // Entries stay (each Scope pops exactly its own), they just stop naming us.
  for (Realm*& entry : g_scopeStack) {
    if (entry == this) entry = nullptr;
  }
  liveRealms().erase(this);
  if (st.detached || !Runtime::isLive(st.runtime) || st.runtime->isShutdown()) return;
  JSContext* ctx = st.ctx;
  detachRealmForShutdown(*this);
  st.runtime->unregisterRealm(*this);
  st.runtime->releaseContext(ctx);
}

void Realm::setDocument(dom::Document& document) {
  State& st = *state_;
  if (st.document == &document) return;
  auto& documents = documentRealms();
  if (st.document) {
    auto it = documents.find(st.document);
    if (it != documents.end() && it->second == this) documents.erase(it);
  }
  auto& contexts = contextRealms();
  auto it = contexts.find(st.context);
  if (it != contexts.end() && it->second == this) contexts.erase(it);
  st.document = &document;
  st.context = &document;  // a Window's settings object is its Document (ARCHITECTURE.md §6.10)
  documents[st.document] = this;
  contexts[st.context] = this;
}

Runtime& Realm::runtime() const { return *state_->runtime; }
dom::ExecutionContext& Realm::executionContext() const { return *state_->context; }
Realm::GlobalKind Realm::globalKind() const { return state_->kind; }
ScriptWrappable& Realm::globalObject() const { return *state_->globalObject; }
const WrapperTypeInfo& Realm::globalType() const { return *state_->globalType; }
uint64_t Realm::serial() const { return state_->serial; }
bool Realm::isAlive() const {
  return !state_->detached && Runtime::isLive(state_->runtime) && !state_->runtime->isShutdown();
}
dom::Document* Realm::document() const { return state_->document; }
const url::URL& Realm::baseURL() const { return state_->context->baseURL(); }
const std::string& Realm::origin() const { return state_->context->origin(); }
ModuleMap& Realm::moduleMap() { return *state_->moduleMap; }
size_t Realm::rootCount() const { return state_->roots.size(); }

void Realm::addRoot(ScriptWrappable& object) {
  if (!isAlive()) return;
  JSValue wrapper = toJS(*this, &object);
  if (JS_IsObject(wrapper))
    state_->roots.push_back(wrapper);
  else
    JS_FreeValue(state_->ctx, wrapper);
}

// ScriptHost::documentDetached (ARCHITECTURE.md §6.9): the roots, the active
// holds and the cross-origin proxy cache go, so the old tree is collectable.
void Realm::releaseRoots() {
  State& st = *state_;
  if (!isAlive()) return;
  std::vector<JSValue> values;
  values.swap(st.roots);
  for (auto& entry : st.crossOriginProxies) values.push_back(entry.second.second);
  st.crossOriginProxies.clear();
  for (auto& entry : st.crossOriginLocations) values.push_back(entry.second.second);
  st.crossOriginLocations.clear();
  clearActiveList(*st.runtime, this);
  for (JSValue v : values) JS_FreeValue(st.ctx, v);
}

Realm* Realm::current() {
  if (JSContext* ctx = BindingCallScope::currentContext()) {
    if (Realm* realm = realmFor(ctx); realm && realm->isAlive()) return realm;
  }
  return g_scopeStack.empty() ? nullptr : g_scopeStack.back();
}
Realm* Realm::entry() { return g_scopeStack.empty() ? nullptr : g_scopeStack.front(); }
Realm* Realm::incumbent() { return entry(); }
size_t Realm::executionContextDepth() { return g_scopeStack.size(); }

Realm* Realm::forDocument(dom::Document& document) {
  auto& map = documentRealms();
  auto it = map.find(&document);
  return it == map.end() ? nullptr : it->second;
}

Realm* Realm::forExecutionContext(dom::ExecutionContext& context) {
  if (Realm* realm = realmForExecutionContextInternal(&context)) return realm;
  if (dom::Document* document = context.responsibleDocument()) return forDocument(*document);
  return nullptr;
}

Realm* Realm::relevantFor(const ScriptValue& object) {
  JSValueConst v = raw(object);
  if (Realm* realm = relevantRealmOf(v)) return realm;
  // The global of a realm is not a wrapper: the global -> Realm map.
  auto* runtime = static_cast<Runtime*>(object.slot().runtime());
  if (JS_IsObject(v) && Runtime::isLive(runtime)) return runtime->realmForGlobal(JS_VALUE_GET_PTR(v));
  return nullptr;
}

// HTML §8.1.4.4 "prepare to run script" / "clean up after running script".
Realm::Scope::Scope(Realm& realm) : runtime_(&realm.runtime()) {
  g_scopeStack.push_back(&realm);
  if (g_scopeStack.size() == 1) realm.runtime().scriptStarted();
}

Realm::Scope::~Scope() {
  if (g_scopeStack.empty()) return;
  g_scopeStack.pop_back();
  // Step 3 of "clean up after running script": a microtask checkpoint when
  // the JavaScript execution context stack is empty (also when the realm
  // went away meanwhile: its runtime's other realms may have queued jobs).
  if (g_scopeStack.empty() && Runtime::isLive(runtime_) && !runtime_->isShutdown())
    runtime_->eventLoop().performMicrotaskCheckpoint();
}

void setInterfaceInstaller(InterfaceInstaller installer) { g_installer = installer; }
InterfaceInstaller interfaceInstaller() { return g_installer; }

// --- quickjs_interop.h ---------------------------------------------------------------

JSAtom wellKnownSymbol(JSContext* ctx, const char* name) {
  if (Runtime* runtime = runtimeFor(ctx)) {
    const auto& cache = runtime->state().wellKnownSymbols;
    auto it = cache.find(name);
    if (it != cache.end()) return JS_DupAtom(ctx, it->second);
  }
  // Not one of the captured names: the current global's Symbol[name].
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue symbol = JS_GetPropertyStr(ctx, global, "Symbol");
  JSValue value = JS_IsException(symbol) ? JS_EXCEPTION : JS_GetPropertyStr(ctx, symbol, name);
  JSAtom atom = JS_IsSymbol(value) ? JS_ValueToAtom(ctx, value) : JS_NewAtom(ctx, name);
  if (JS_IsException(value)) JS_FreeValue(ctx, JS_GetException(ctx));
  JS_FreeValue(ctx, value);
  JS_FreeValue(ctx, symbol);
  JS_FreeValue(ctx, global);
  return atom;
}

void defineToStringTag(JSContext* ctx, JSValueConst object, const char* tag) {
  JSAtom atom = wellKnownSymbol(ctx, "toStringTag");
  JS_DefinePropertyValue(ctx, object, atom, JS_NewString(ctx, tag), JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, atom);
}

JSContext* context(Realm& realm) { return realm.state().ctx; }
JSValueConst global(Realm& realm) { return realm.state().global; }
JSRuntime* rawRuntime(Runtime& runtime) { return runtime.rawRuntime(); }
Runtime* runtimeFor(JSContext* ctx) { return ctx ? Runtime::fromRaw(JS_GetRuntime(ctx)) : nullptr; }
Realm* realmFor(JSContext* ctx) { return ctx ? static_cast<Realm*>(JS_GetContextOpaque(ctx)) : nullptr; }

JSValue prototypeFor(Realm& realm, const WrapperTypeInfo& type) {
  Realm::State& st = realm.state();
  JSContext* ctx = st.ctx;
  auto it = st.prototypes.find(&type);
  if (it != st.prototypes.end()) return JS_DupValue(ctx, it->second);
  JSValue proto;
  if (type.parent) {
    JSValue parent = prototypeFor(realm, *type.parent);
    proto = JS_NewObjectProto(ctx, parent);
    JS_FreeValue(ctx, parent);
  } else {
    proto = JS_NewObject(ctx);  // [[Prototype]] = %Object.prototype%
  }
  defineToStringTag(ctx, proto, type.interfaceName);
  st.prototypes.emplace(&type, JS_DupValue(ctx, proto));
  realm.runtime().state().interfacePrototypes.insert(JS_VALUE_GET_PTR(proto));
  if (ClassId id = realm.runtime().classIdFor(type)) JS_SetClassProto(ctx, id, JS_DupValue(ctx, proto));
  if (type.installPrototype) type.installPrototype(realm, proto);
  return proto;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
