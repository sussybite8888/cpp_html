// CPP_HTML_ENABLE_JS=OFF (docs/design/js.md §9, ARCHITECTURE.md §6.7): inert
// implementations of the public js headers so webapi and browser compile and
// link unchanged. Runtime and Realm keep their bookkeeping (event loop,
// execution context, realm per document), scripts never run, every
// ScriptValue stays empty (undefined), ScriptHostImpl reports scripting
// disabled, and the ScriptHooks keep their no-op defaults.
#if !CPP_HTML_ENABLE_JS

#include <algorithm>
#include <unordered_map>
#include <vector>

#include "base/assert.h"
#include "base/event_loop.h"
#include "base/time.h"
#include "dom/document.h"
#include "dom/execution_context.h"
#include "js/console.h"
#include "js/promise_bridge.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/module_map.h"
#include "js/script/script_host.h"
#include "js/structured_clone.h"
#include "js/value.h"

namespace web::js {

// The JS-off build never sees js/wrapper.h (it needs quickjs.h); this
// minimal definition gives untyped realms a global type to return.
struct WrapperTypeInfo {
  const char* interfaceName;
};

namespace {
constexpr WrapperTypeInfo kWindowPlaceholder{"Window"};
constexpr WrapperTypeInfo kWorkerPlaceholder{"DedicatedWorkerGlobalScope"};
uint64_t g_nextSerial = 1;
std::vector<Runtime*>& liveRuntimes() {
  static auto* runtimes = new std::vector<Runtime*>();
  return *runtimes;
}
std::unordered_map<const dom::Document*, Realm*>& documentRealms() {
  static auto* map = new std::unordered_map<const dom::Document*, Realm*>();
  return *map;
}
InterfaceInstaller g_installer = nullptr;
}  // namespace

// --- Runtime ---------------------------------------------------------------------------

struct Runtime::State {
  EventLoop* loop = nullptr;
  bool shutdown = false;
  bool deterministic = false;
  double lastRealmCreation = 0;
  std::vector<Realm*> realms;
};

Runtime::Runtime(EventLoop& loop) : state_(std::make_unique<State>()) {
  state_->loop = &loop;
  liveRuntimes().push_back(this);
}
Runtime::~Runtime() {
  shutdown();
  auto& all = liveRuntimes();
  all.erase(std::remove(all.begin(), all.end(), this), all.end());
}
void Runtime::shutdown() { state_->shutdown = true; }
bool Runtime::isShutdown() const { return state_->shutdown; }
ClassId Runtime::classIdFor(const WrapperTypeInfo&) { return 0; }
void Runtime::runGC() {}
bool Runtime::inGC() const { return false; }
void Runtime::setExecutionTimeLimit(double) {}
void Runtime::setMemoryLimit(size_t) {}
Realm* Runtime::realmForGlobal(const void*) const { return nullptr; }
size_t Runtime::liveWrapperCount() const { return 0; }
size_t Runtime::contextCount() const { return 0; }
size_t Runtime::memoryUsedBytes() const { return 0; }
Runtime* Runtime::current() { return liveRuntimes().empty() ? nullptr : liveRuntimes().back(); }
bool Runtime::isLive(const void* runtime) {
  const auto& all = liveRuntimes();
  return runtime && std::find(all.begin(), all.end(), runtime) != all.end();
}
EventLoop& Runtime::eventLoop() const { return *state_->loop; }
void Runtime::performMicrotaskCheckpoint() {}
bool Runtime::hasPendingMicrotasks() const { return false; }
double Runtime::wallClockMs() const { return wallClockNow(); }
size_t Runtime::liveSlotCount() const { return 0; }
const std::vector<Realm*>& Runtime::realms() const { return state_->realms; }
double Runtime::lastRealmCreationSeconds() const { return state_->lastRealmCreation; }
void Runtime::registerRealm(Realm& realm, const void*) { state_->realms.push_back(&realm); }
void Runtime::unregisterRealm(Realm& realm) {
  auto& realms = state_->realms;
  realms.erase(std::remove(realms.begin(), realms.end(), &realm), realms.end());
}
bool Runtime::isRealmAlive(const Realm* realm) const {
  return std::find(state_->realms.begin(), state_->realms.end(), realm) != state_->realms.end();
}
bool Runtime::inFinalizer() const { return false; }
void Runtime::setDeterministic(bool deterministic) { state_->deterministic = deterministic; }
bool Runtime::isDeterministic() const { return state_->deterministic; }
bool Runtime::consumeInterrupted() { return false; }
size_t Runtime::temporaryRootCount() const { return 0; }
size_t Runtime::activeWrapperCount() const { return 0; }
size_t Runtime::pendingRehomingCount() const { return 0; }
// The "js module only" members: inert (nothing ever reaches QuickJS).
JSRuntime* Runtime::rawRuntime() const { return nullptr; }
JSContext* Runtime::utilityContext() const { return nullptr; }
void Runtime::registerContext(JSContext*) {}
void Runtime::linkSlot(JSValueSlot&) {}
void Runtime::unlinkSlot(JSValueSlot&) {}
void Runtime::adjustWrapperCount(int) {}
void Runtime::setInGC(bool) {}
void Runtime::scriptStarted() {}
bool Runtime::shouldInterrupt() const { return false; }
// C++ microtasks still run (EventLoop's own queue): JS-off pages keep their
// Promise continuations.
void Runtime::enqueueCppMicrotask(std::function<void()> task) {
  if (task && !state_->shutdown) state_->loop->queueMicrotask(std::move(task));
}
void Runtime::runCppMicrotask(int64_t) {}
void Runtime::setLastRealmCreationSeconds(double seconds) { state_->lastRealmCreation = seconds; }
Runtime* Runtime::fromRaw(JSRuntime*) { return nullptr; }

// --- Realm -----------------------------------------------------------------------------

struct Realm::State {
  Runtime* runtime = nullptr;
  GlobalKind kind = GlobalKind::Window;
  ScriptWrappable* globalObject = nullptr;
  const WrapperTypeInfo* globalType = nullptr;
  dom::ExecutionContext* context = nullptr;
  dom::Document* document = nullptr;
  uint64_t serial = 0;
  std::unique_ptr<ModuleMap> moduleMap;
};

Realm::Realm(Runtime& runtime, GlobalKind kind, ScriptWrappable& globalObject, const WrapperTypeInfo& globalType,
             dom::ExecutionContext& context)
    : Realm(runtime, kind, globalObject, context) {
  state_->globalType = &globalType;
}

Realm::Realm(Runtime& runtime, GlobalKind kind, ScriptWrappable& globalObject, dom::ExecutionContext& context)
    : state_(std::make_unique<State>()) {
  state_->serial = g_nextSerial++;
  state_->globalType = kind == GlobalKind::Window ? &kWindowPlaceholder : &kWorkerPlaceholder;
  state_->runtime = &runtime;
  state_->kind = kind;
  state_->globalObject = &globalObject;
  state_->context = &context;
  state_->document = context.responsibleDocument();
  state_->moduleMap = std::make_unique<ModuleMap>(*this);
  if (state_->document) documentRealms()[state_->document] = this;
  runtime.registerRealm(*this, nullptr);
}

Realm::~Realm() {
  if (state_->document) {
    auto it = documentRealms().find(state_->document);
    if (it != documentRealms().end() && it->second == this) documentRealms().erase(it);
  }
  if (Runtime::isLive(state_->runtime)) state_->runtime->unregisterRealm(*this);
}

void Realm::setDocument(dom::Document& document) {
  if (state_->document == &document) return;
  if (state_->document) {
    auto it = documentRealms().find(state_->document);
    if (it != documentRealms().end() && it->second == this) documentRealms().erase(it);
  }
  state_->document = &document;
  state_->context = &document;
  documentRealms()[&document] = this;
}

Runtime& Realm::runtime() const { return *state_->runtime; }
dom::ExecutionContext& Realm::executionContext() const { return *state_->context; }
Realm::GlobalKind Realm::globalKind() const { return state_->kind; }
ScriptWrappable& Realm::globalObject() const { return *state_->globalObject; }
const WrapperTypeInfo& Realm::globalType() const { return *state_->globalType; }
uint64_t Realm::serial() const { return state_->serial; }
Realm* Realm::forExecutionContext(dom::ExecutionContext& context) {
  if (dom::Document* document = context.responsibleDocument()) return forDocument(*document);
  for (Runtime* runtime : liveRuntimes()) {
    for (Realm* realm : runtime->realms()) {
      if (&realm->executionContext() == &context) return realm;
    }
  }
  return nullptr;
}
bool Realm::isAlive() const { return false; }  // no context to run anything in
dom::Document* Realm::document() const { return state_->document; }
const url::URL& Realm::baseURL() const { return state_->context->baseURL(); }
const std::string& Realm::origin() const { return state_->context->origin(); }
void Realm::addRoot(ScriptWrappable&) {}
void Realm::releaseRoots() {}
size_t Realm::rootCount() const { return 0; }
ModuleMap& Realm::moduleMap() { return *state_->moduleMap; }
Realm* Realm::current() { return nullptr; }
Realm* Realm::entry() { return nullptr; }
Realm* Realm::incumbent() { return nullptr; }
Realm* Realm::forDocument(dom::Document& document) {
  auto it = documentRealms().find(&document);
  return it == documentRealms().end() ? nullptr : it->second;
}
Realm* Realm::relevantFor(const ScriptValue&) { return nullptr; }
Realm::Scope::Scope(Realm& realm) : runtime_(&realm.runtime()) {}
Realm::Scope::~Scope() {}
size_t Realm::executionContextDepth() { return 0; }
void setInterfaceInstaller(InterfaceInstaller installer) { g_installer = installer; }
InterfaceInstaller interfaceInstaller() { return g_installer; }

// --- values (always empty) -----------------------------------------------------------------

ScriptValue ScriptValue::undefined() { return ScriptValue(); }
ScriptValue ScriptValue::null() { return ScriptValue(); }
bool ScriptValue::isUndefined() const { return true; }
bool ScriptValue::isNull() const { return false; }
bool ScriptValue::isObject() const { return false; }
bool ScriptValue::isFunction() const { return false; }
bool ScriptValue::isString() const { return false; }
bool ScriptValue::isNumber() const { return false; }
bool ScriptValue::isBoolean() const { return false; }
bool ScriptValue::isBigInt() const { return false; }
bool ScriptValue::isSymbol() const { return false; }
std::optional<double> ScriptValue::asNumber() const { return std::nullopt; }
std::optional<bool> ScriptValue::asBoolean() const { return std::nullopt; }
std::optional<String> ScriptValue::asString() const { return std::nullopt; }
bool ScriptValue::strictEquals(const ScriptValue&) const { return true; }  // undefined === undefined
void ValueHandle::set(ScriptWrappable&, const ScriptValue&) {}

// --- promises ------------------------------------------------------------------------------

RefPtr<ScriptPromiseResolver> ScriptPromiseResolver::create(Realm& realm) {
  return adoptRef(new ScriptPromiseResolver(realm));
}
ScriptPromiseResolver::ScriptPromiseResolver(Realm& realm) : realm_(&realm), runtime_(&realm.runtime()) {}
ScriptPromiseResolver::~ScriptPromiseResolver() = default;
Realm* ScriptPromiseResolver::realm() const {
  (void)realm_;
  return nullptr;  // no realm is ever alive without JavaScript
}
ScriptValue ScriptPromiseResolver::promise() const { return ScriptValue(); }
void ScriptPromiseResolver::settle(bool, const ScriptValue&) { settled_ = true; }
void ScriptPromiseResolver::resolve(const ScriptValue& v) { settle(true, v); }
void ScriptPromiseResolver::resolveUndefined() { settle(true, ScriptValue()); }
void ScriptPromiseResolver::resolveWithJSON(const String&) { settle(true, ScriptValue()); }
void ScriptPromiseResolver::reject(const ScriptValue& v) { settle(false, v); }
void ScriptPromiseResolver::reject(DOMExceptionCode, const String&) { settle(false, ScriptValue()); }
void ScriptPromiseResolver::reject(ExceptionState& es) {
  es.clear();
  settle(false, ScriptValue());
}
ScriptValue toScriptValue(Realm&, Promise&) { return ScriptValue(); }
RefPtr<Promise> promiseFromScriptValue(Realm&, const ScriptValue& value) {
  return Promise::resolved(PromiseValue(value.slot()));
}

// --- structured serialization: C++ callers only (every ScriptValue is undefined) ----------

RefPtr<SerializedScriptValue> StructuredSerializer::serialize(Realm&, const ScriptValue&,
                                                              const std::vector<ScriptValue>& transfer,
                                                              ExceptionState& es) {
  if (!transfer.empty()) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "Transferring objects is not supported.");
    return nullptr;
  }
  return SerializedScriptValue::undefinedValue();
}
RefPtr<SerializedScriptValue> StructuredSerializer::serializeForStorage(Realm& realm, const ScriptValue& value,
                                                                        ExceptionState& es) {
  return serialize(realm, value, {}, es);
}
ScriptValue StructuredSerializer::deserialize(Realm&, const SerializedScriptValue&, ExceptionState&) {
  return ScriptValue();
}
ScriptValue structuredClone(dom::ExecutionContext&, const ScriptValue& value, const StructuredSerializeOptions& options,
                            ExceptionState& es) {
  if (!options.transfer.empty()) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "Transferring objects is not supported.");
    return ScriptValue();
  }
  return value;  // every value is undefined without JavaScript
}

// --- script host: scripting disabled -----------------------------------------------------------

ScriptHostImpl::ScriptHostImpl(Runtime* runtime) : runtime_(runtime) {}
ScriptHostImpl::~ScriptHostImpl() = default;
bool ScriptHostImpl::scriptingEnabled() const { return false; }
bool ScriptHostImpl::runClassicScript(dom::Document&, const String&, const url::URL&, int, bool) { return false; }
void ScriptHostImpl::fetchModuleGraph(dom::Document& doc, const dom::ModuleSource&, const dom::ModuleFetchOptions&,
                                      std::function<void(RefPtr<dom::ModuleScript>)> ready) {
  if (ready)
    doc.eventLoop().postTask(TaskSource::Networking, [ready = std::move(ready)] { ready(nullptr); }, &doc.taskGroup());
}
void ScriptHostImpl::evaluateModuleScript(dom::Document&, dom::ModuleScript&) {}
void ScriptHostImpl::registerImportMap(dom::Document&, const String&, const url::URL&) {}
RefPtr<dom::EventListener> ScriptHostImpl::createAttributeEventHandler(dom::Element&, const AtomicString&,
                                                                       const String&, const url::URL&, int) {
  return nullptr;
}
std::optional<String> ScriptHostImpl::runJavascriptUrl(dom::Document&, const String&) { return std::nullopt; }
void ScriptHostImpl::documentDetached(dom::Document&) {}
void ScriptHostImpl::performMicrotaskCheckpoint() {
  if (runtime_) runtime_->eventLoop().performMicrotaskCheckpoint();
}
void ScriptHostImpl::reportException(dom::Document&, const String&, const url::URL&, int, int) {}

void setConsoleSink(ConsoleSink, void*) {}

ClassicScriptResult evaluateClassicScript(Realm&, const String&, const url::URL&, int, bool) { return {}; }
bool runClassicScript(Realm&, const String&, const url::URL&, int, bool) { return false; }

}  // namespace web::js

#endif  // !CPP_HTML_ENABLE_JS
