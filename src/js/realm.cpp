// js::Realm creation, roots and the execution-context stack
// (docs/design/js.md §2 and §7, ARCHITECTURE.md §6.3, §6.9).
// Owner after wave 0: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/realm.h"

#include <cmath>
#include <unordered_map>
#include <vector>

#include "base/assert.h"
#include "base/event_loop.h"
#include "base/time.h"
#include "dom/execution_context.h"
#include "js/bootstrap/bootstrap.h"
#include "js/gc.h"
#include "js/quickjs_interop.h"
#include "js/runtime.h"
#include "js/script/module_map.h"
#include "js/wrapper.h"

namespace web::js {

struct Realm::State {
  Runtime* runtime = nullptr;
  GlobalKind kind = GlobalKind::Window;
  ScriptWrappable* globalObject = nullptr;
  const WrapperTypeInfo* globalType = nullptr;
  dom::ExecutionContext* context = nullptr;
  dom::Document* document = nullptr;
  JSContext* ctx = nullptr;   // JS_DupContext reference held for the realm's lifetime
  JSValue global = JS_UNDEFINED;  // counted
  JSValue originalDate = JS_UNDEFINED;  // the intrinsic Date the virtual-clock wrapper forwards to
  std::unordered_map<const WrapperTypeInfo*, JSValue> prototypes;  // counted
  std::vector<JSValue> roots;  // realm roots: counted, never reported
  ActiveList activeList;
  std::unique_ptr<ModuleMap> moduleMap;
  bool detached = false;
};

namespace {

InterfaceInstaller g_installer = nullptr;
std::vector<Realm*> g_scopeStack;  // host execution-context stack (js.md §7)

std::unordered_map<const dom::Document*, Realm*>& documentRealms() {
  static auto* map = new std::unordered_map<const dom::Document*, Realm*>();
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

void freeRealmValues(Realm::State& st) {
  JSContext* ctx = st.ctx;
  for (JSValue v : st.roots) JS_FreeValue(ctx, v);
  st.roots.clear();
  st.activeList.clear(JS_GetRuntime(ctx));
  for (auto& entry : st.prototypes) JS_FreeValue(ctx, entry.second);
  st.prototypes.clear();
  JS_FreeValue(ctx, st.originalDate);
  st.originalDate = JS_UNDEFINED;
  JS_FreeValue(ctx, st.global);
  st.global = JS_UNDEFINED;
  if (st.moduleMap) st.moduleMap->clear();
}

}  // namespace

// Releases everything the realm holds; the context itself is freed by the
// Runtime (contexts outlive their Realm objects until shutdown, because
// pending QuickJS jobs keep raw context pointers).
void detachRealmForShutdown(Realm& realm) {
  Realm::State& st = realm.state();
  if (st.detached) return;
  st.detached = true;
  releaseBootstrapState(realm);
  freeRealmValues(st);
  JS_SetContextOpaque(st.ctx, nullptr);
  JS_FreeContext(st.ctx);
  if (st.document) {
    auto& map = documentRealms();
    auto it = map.find(st.document);
    if (it != map.end() && it->second == &realm) map.erase(it);
  }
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

  // Step 1: raw context plus the explicit intrinsic list.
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
  st.document = st.context->responsibleDocument();
  st.moduleMap = std::make_unique<ModuleMap>(*this);

  // Step 4: global -> Realm (before the registry runs, which may consult it).
  runtime.registerRealm(*this, JS_VALUE_GET_PTR(st.global));
  if (st.document) documentRealms()[st.document] = this;

  // Step 3: every exposed interface, eagerly.
  if (g_installer) g_installer(*this);

  // Step 2: the global's prototype chain (the global itself stays a plain
  // JS_CLASS_OBJECT without WrapperData, ARCHITECTURE.md §6.3).
  JSValue globalProto = prototypeFor(*this, globalType);
  if (st.kind == GlobalKind::Window) {
    // WindowProperties (HTML §7.2.3.4): an exotic named-properties object in
    // js-runtime-gc; a plain object with its class string in wave 0.
    JSValue windowProperties = JS_NewObjectProto(ctx, globalProto);
    defineToStringTag(ctx, windowProperties, "WindowProperties");
    JS_SetPrototype(ctx, st.global, windowProperties);
    JS_FreeValue(ctx, windowProperties);
  } else {
    JS_SetPrototype(ctx, st.global, globalProto);
  }
  JS_FreeValue(ctx, globalProto);

  // Step 5: virtual-clock Date; no SharedArrayBuffer (not cross-origin isolated).
  installVirtualDate(*this, ctx, st.global);
  if (st.kind == GlobalKind::Window) {
    JSAtom sab = JS_NewAtom(ctx, "SharedArrayBuffer");
    JS_DeleteProperty(ctx, st.global, sab, 0);
    JS_FreeAtom(ctx, sab);
  }

  // Wave-0 bootstrap globals for the names the registry did not define.
  installBootstrapGlobals(*this);
  runtime.setLastRealmCreationSeconds(monotonicNow() - start);
}

Realm::~Realm() {
  State& st = *state_;
  for (auto it = g_scopeStack.begin(); it != g_scopeStack.end();) it = *it == this ? g_scopeStack.erase(it) : it + 1;
  if (st.detached || !Runtime::isLive(st.runtime) || st.runtime->isShutdown()) return;
  detachRealmForShutdown(*this);
  st.runtime->unregisterRealm(*this);
}

Runtime& Realm::runtime() const { return *state_->runtime; }
dom::ExecutionContext& Realm::executionContext() const { return *state_->context; }
Realm::GlobalKind Realm::globalKind() const { return state_->kind; }
ScriptWrappable& Realm::globalObject() const { return *state_->globalObject; }
const WrapperTypeInfo& Realm::globalType() const { return *state_->globalType; }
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

void Realm::releaseRoots() {
  State& st = *state_;
  if (!isAlive()) return;
  for (JSValue v : st.roots) JS_FreeValue(st.ctx, v);
  st.roots.clear();
  st.activeList.clear(JS_GetRuntime(st.ctx));
}

Realm* Realm::current() { return g_scopeStack.empty() ? nullptr : g_scopeStack.back(); }
Realm* Realm::entry() { return g_scopeStack.empty() ? nullptr : g_scopeStack.front(); }
Realm* Realm::incumbent() { return entry(); }
size_t Realm::executionContextDepth() { return g_scopeStack.size(); }

Realm* Realm::forDocument(dom::Document& document) {
  auto& map = documentRealms();
  auto it = map.find(&document);
  return it == map.end() ? nullptr : it->second;
}

Realm* Realm::relevantFor(const ScriptValue& object) {
  WrapperData* data = wrapperDataOf(raw(object));
  return data ? data->relevantRealm : nullptr;
}

// HTML §8.1.4.4 "prepare to run script" / "clean up after running script".
Realm::Scope::Scope(Realm& realm) {
  g_scopeStack.push_back(&realm);
  if (g_scopeStack.size() == 1) realm.runtime().scriptStarted();
}

Realm::Scope::~Scope() {
  if (g_scopeStack.empty()) return;
  Realm* realm = g_scopeStack.back();
  g_scopeStack.pop_back();
  // Step 3 of "clean up after running script": a microtask checkpoint when
  // the JavaScript execution context stack is empty.
  if (g_scopeStack.empty() && realm->isAlive()) realm->runtime().eventLoop().performMicrotaskCheckpoint();
}

void setInterfaceInstaller(InterfaceInstaller installer) { g_installer = installer; }
InterfaceInstaller interfaceInstaller() { return g_installer; }

// --- quickjs_interop.h ---------------------------------------------------------------

JSAtom wellKnownSymbol(JSContext* ctx, const char* name) {
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue symbol = JS_GetPropertyStr(ctx, global, "Symbol");
  JSValue value = JS_GetPropertyStr(ctx, symbol, name);
  JSAtom atom = JS_ValueToAtom(ctx, value);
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
  if (ClassId id = realm.runtime().classIdFor(type)) JS_SetClassProto(ctx, id, JS_DupValue(ctx, proto));
  if (type.installPrototype) type.installPrototype(realm, proto);
  return proto;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
