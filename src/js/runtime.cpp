// js::Runtime (docs/design/js.md §2, ARCHITECTURE.md §6.8-§6.9, §8.3).
// Owner after wave 0: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/runtime.h"

#include <pthread.h>

#include <algorithm>
#include <unordered_map>

#include "base/assert.h"
#include "base/event_loop.h"
#include "base/log.h"
#include "base/time.h"
#include "js/exceptions.h"
#include "js/gc.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/wrapper.h"

namespace web::js {

void detachRealmForShutdown(Realm& realm);  // realm.cpp

namespace {

std::vector<Runtime*>& liveRuntimes() {
  static auto* runtimes = new std::vector<Runtime*>();
  return *runtimes;
}

// JSClassIDs are process-wide (JS_NewClassID); each runtime registers the
// class with JS_NewClass on first use.
std::unordered_map<const WrapperTypeInfo*, JSClassID>& classIds() {
  static auto* ids = new std::unordered_map<const WrapperTypeInfo*, JSClassID>();
  return *ids;
}

}  // namespace

bool isWrapperClassId(JSClassID id) {
  if (id == 0) return false;
  for (const auto& entry : classIds()) {
    if (entry.second == id) return true;
  }
  return false;
}

struct Runtime::State {
  EventLoop* loop = nullptr;
  JSRuntime* rt = nullptr;
  JSContext* utility = nullptr;
  std::vector<JSContext*> contexts;  // the original reference of every realm context
  std::vector<Realm*> realms;
  std::unordered_map<const void*, Realm*> globals;
  std::unordered_map<const WrapperTypeInfo*, ClassId> classes;
  JSValueSlot* liveHead = nullptr;
  size_t liveCount = 0;
  size_t wrapperCount = 0;
  bool shutdown = false;
  bool interruptAll = false;
  int gcDepth = 0;
  double timeLimit = 0;
  double scriptStart = 0;
  double wallOffsetSeconds = 0;  // wall clock (s) - monotonic clock (s) at construction
  double lastRealmCreation = 0;
  // C++ microtasks waiting as QuickJS jobs (ARCHITECTURE.md §8.3).
  std::unordered_map<int64_t, Task> cppMicrotasks;
  int64_t nextMicrotask = 1;
  bool inCheckpoint = false;
};

namespace {

// JSJobFunc trampoline: argv[0] indexes the side table of C++ Tasks.
JSValue cppMicrotaskJob(JSContext* ctx, int argc, JSValueConst* argv) {
  Runtime* runtime = runtimeFor(ctx);
  int64_t id = 0;
  if (!runtime || argc < 1 || JS_ToInt64(ctx, &id, argv[0]) < 0) return JS_UNDEFINED;
  runtime->runCppMicrotask(id);
  return JS_UNDEFINED;
}

// The calling thread's stack size minus a 1 MB margin for C++ frames below
// QuickJS, capped at Runtime::kMaxStackSize.
size_t effectiveMaxStackSize() {
  size_t stack = 0;
#if defined(__APPLE__)
  stack = pthread_get_stacksize_np(pthread_self());
#elif defined(__linux__)
  pthread_attr_t attr;
  if (pthread_getattr_np(pthread_self(), &attr) == 0) {
    pthread_attr_getstacksize(&attr, &stack);
    pthread_attr_destroy(&attr);
  }
#endif
  constexpr size_t kMargin = 1u << 20;
  if (stack <= 2 * kMargin) return Runtime::kMaxStackSize;  // unknown: trust the engine thread contract
  return std::min(Runtime::kMaxStackSize, stack - kMargin);
}

int interruptHandler(JSRuntime*, void* opaque) {
  auto* runtime = static_cast<Runtime*>(opaque);
  return runtime->shouldInterrupt() ? 1 : 0;
}

}  // namespace

Runtime::Runtime(EventLoop& loop) : state_(std::make_unique<State>()) {
  State& s = *state_;
  s.loop = &loop;
  s.rt = JS_NewRuntime();
  CHECK_MSG(s.rt, "JS_NewRuntime failed");
  JS_SetRuntimeOpaque(s.rt, this);
  // ARCHITECTURE.md §6.8: constructed on the engine thread (64 MB stack), so
  // the 32 MB limit lets a recursion depth of 8000 succeed and deeper
  // recursion throw RangeError. On a thread with a smaller stack (a test's
  // main thread) the limit is capped below the real stack, so recursion
  // still throws instead of overflowing.
  JS_UpdateStackTop(s.rt);
  JS_SetMaxStackSize(s.rt, effectiveMaxStackSize());
  JS_SetInterruptHandler(s.rt, interruptHandler, this);
  s.utility = JS_NewContextRaw(s.rt);
  CHECK_MSG(s.utility, "JS_NewContextRaw failed");
  JS_SetContextOpaque(s.utility, nullptr);
  s.wallOffsetSeconds = wallClockNow() / 1000.0 - monotonicNow();
  retainScriptHooks();
  // One FIFO microtask queue: C++ microtasks become QuickJS jobs.
  loop.setMicrotaskEnqueuer([this](Task task) { enqueueCppMicrotask(std::move(task)); });
  loop.setMicrotaskRunner([this] { performMicrotaskCheckpoint(); });
  liveRuntimes().push_back(this);
}

Runtime::~Runtime() {
  shutdown();
  auto& all = liveRuntimes();
  all.erase(std::remove(all.begin(), all.end(), this), all.end());
}

bool Runtime::isShutdown() const { return state_->shutdown; }
EventLoop& Runtime::eventLoop() const { return *state_->loop; }
JSRuntime* Runtime::rawRuntime() const { return state_->rt; }
JSContext* Runtime::utilityContext() const { return state_->utility; }
const std::vector<Realm*>& Runtime::realms() const { return state_->realms; }
size_t Runtime::liveSlotCount() const { return state_->liveCount; }
size_t Runtime::liveWrapperCount() const { return state_->wrapperCount; }
bool Runtime::inGC() const { return state_->gcDepth > 0; }
double Runtime::lastRealmCreationSeconds() const { return state_->lastRealmCreation; }
void Runtime::setLastRealmCreationSeconds(double seconds) { state_->lastRealmCreation = seconds; }

bool Runtime::isLive(const void* runtime) {
  if (!runtime) return false;
  const auto& all = liveRuntimes();
  return std::find(all.begin(), all.end(), runtime) != all.end();
}

Runtime* Runtime::fromRaw(JSRuntime* rt) { return rt ? static_cast<Runtime*>(JS_GetRuntimeOpaque(rt)) : nullptr; }

Runtime* Runtime::current() {
  if (Realm* realm = Realm::current()) return &realm->runtime();
  auto& all = liveRuntimes();
  for (auto it = all.rbegin(); it != all.rend(); ++it) {
    if (!(*it)->isShutdown()) return *it;
  }
  return nullptr;
}

void Runtime::setInGC(bool entering) {
  state_->gcDepth += entering ? 1 : -1;
  noteGCDepth(entering ? 1 : -1);
}

void Runtime::adjustWrapperCount(int delta) {
  if (delta < 0 && state_->wrapperCount < static_cast<size_t>(-delta)) {
    state_->wrapperCount = 0;
    return;
  }
  state_->wrapperCount += delta;
}

// --- live-slot list (ARCHITECTURE.md §6.9 step 4) --------------------------------------

void Runtime::linkSlot(JSValueSlot& slot) {
  State& s = *state_;
  slot.linkPrev = nullptr;
  slot.linkNext = s.liveHead;
  if (s.liveHead) s.liveHead->linkPrev = &slot;
  s.liveHead = &slot;
  ++s.liveCount;
}

void Runtime::unlinkSlot(JSValueSlot& slot) {
  State& s = *state_;
  if (slot.linkPrev)
    slot.linkPrev->linkNext = slot.linkNext;
  else if (s.liveHead == &slot)
    s.liveHead = slot.linkNext;
  else
    return;  // not linked
  if (slot.linkNext) slot.linkNext->linkPrev = slot.linkPrev;
  slot.linkPrev = slot.linkNext = nullptr;
  if (s.liveCount) --s.liveCount;
}

// --- realms ----------------------------------------------------------------------------

void Runtime::registerContext(JSContext* ctx) { state_->contexts.push_back(ctx); }

void Runtime::registerRealm(Realm& realm, const void* globalObject) {
  state_->realms.push_back(&realm);
  state_->globals[globalObject] = &realm;
}

void Runtime::unregisterRealm(Realm& realm) {
  auto& realms = state_->realms;
  realms.erase(std::remove(realms.begin(), realms.end(), &realm), realms.end());
  for (auto it = state_->globals.begin(); it != state_->globals.end();) {
    if (it->second == &realm)
      it = state_->globals.erase(it);
    else
      ++it;
  }
}

bool Runtime::isRealmAlive(const Realm* realm) const {
  const auto& realms = state_->realms;
  return std::find(realms.begin(), realms.end(), realm) != realms.end();
}

Realm* Runtime::realmForGlobal(const void* globalObject) const {
  auto it = state_->globals.find(globalObject);
  return it == state_->globals.end() ? nullptr : it->second;
}

// --- classes ---------------------------------------------------------------------------

ClassId Runtime::classIdFor(const WrapperTypeInfo& type) {
  State& s = *state_;
  if (s.shutdown) return 0;
  auto it = s.classes.find(&type);
  if (it != s.classes.end()) return it->second;
  JSClassID& id = classIds()[&type];
  JS_NewClassID(s.rt, &id);
  JSClassDef def{};
  def.class_name = type.interfaceName;
  def.finalizer = wrapperFinalizer;
  def.gc_mark = wrapperGCMark;
  def.call = type.call;
  def.exotic = const_cast<JSClassExoticMethods*>(type.exotic);
  if (JS_NewClass(s.rt, id, &def) < 0) return 0;
  s.classes[&type] = id;
  return id;
}

// --- GC, limits ------------------------------------------------------------------------

void Runtime::runGC() {
  State& s = *state_;
  if (s.shutdown) return;
  // The active-list poll before GC (ARCHITECTURE.md §6.5) runs per realm in
  // js-runtime-gc; wave-0 realms have no active wrappers.
  setInGC(true);
  JS_RunGC(s.rt);
  setInGC(false);
}

void Runtime::setExecutionTimeLimit(double seconds) { state_->timeLimit = seconds > 0 ? seconds : 0; }

void Runtime::setMemoryLimit(size_t bytes) {
  if (state_->rt) JS_SetMemoryLimit(state_->rt, bytes);  // 0 = unlimited
}

void Runtime::scriptStarted() { state_->scriptStart = monotonicNow(); }

bool Runtime::shouldInterrupt() const {
  const State& s = *state_;
  if (s.interruptAll) return true;
  // ARCHITECTURE.md §6.8: the per-task script time limit (headless 10 s).
  return s.timeLimit > 0 && Realm::executionContextDepth() > 0 && monotonicNow() - s.scriptStart > s.timeLimit;
}

double Runtime::wallClockMs() const {
  const EventLoop& loop = *state_->loop;
  if (loop.virtualTimeEnabled()) return (loop.now() + state_->wallOffsetSeconds) * 1000.0;
  return wallClockNow();
}

// --- microtasks (HTML §8.1.7.4, ARCHITECTURE.md §8.3) ---------------------------------

void Runtime::enqueueCppMicrotask(Task task) {
  State& s = *state_;
  if (s.shutdown || !task) return;
  int64_t id = s.nextMicrotask++;
  s.cppMicrotasks.emplace(id, std::move(task));
  JSValue arg = JS_NewInt64(s.utility, id);
  if (JS_EnqueueJob(s.utility, cppMicrotaskJob, 1, &arg) < 0) s.cppMicrotasks.erase(id);
}

void Runtime::runCppMicrotask(int64_t id) {
  auto it = state_->cppMicrotasks.find(id);
  if (it == state_->cppMicrotasks.end()) return;  // dropped by shutdown
  Task task = std::move(it->second);
  state_->cppMicrotasks.erase(it);
  if (!state_->shutdown) task();
}

bool Runtime::hasPendingMicrotasks() const { return state_->rt && JS_IsJobPending(state_->rt); }

void Runtime::performMicrotaskCheckpoint() {
  State& s = *state_;
  if (s.shutdown || s.inCheckpoint) return;
  s.inCheckpoint = true;
  applyPendingRehoming(*this);
  for (;;) {
    JSContext* jobContext = nullptr;
    int r = JS_ExecutePendingJob(s.rt, &jobContext);
    if (r == 0) break;
    if (r < 0 && jobContext) reportPendingException(jobContext);
  }
  // Rejected-promise notification (unhandledrejection) is js-script-execution's.
  s.inCheckpoint = false;
}

// --- teardown (ARCHITECTURE.md §6.9 step 4) -------------------------------------------

void Runtime::shutdown() {
  State& s = *state_;
  if (s.shutdown) return;
  // Stop feeding work in: the loop no longer routes microtasks here.
  s.loop->setMicrotaskEnqueuer(nullptr);
  s.loop->setMicrotaskRunner(nullptr);
  s.cppMicrotasks.clear();  // tasks may hold ScriptValues: freed while the runtime still works

  // Pending JS jobs hold values (and raw context pointers): drain them with
  // every script interrupted, so nothing runs to completion at teardown.
  s.interruptAll = true;
  for (int i = 0; i < 1000000 && JS_IsJobPending(s.rt); ++i) {
    JSContext* jobContext = nullptr;
    if (JS_ExecutePendingJob(s.rt, &jobContext) < 0 && jobContext) JS_FreeValue(jobContext, JS_GetException(jobContext));
  }

  // Realm roots, active lists, prototype caches, global references.
  std::vector<Realm*> realms = s.realms;
  for (Realm* realm : realms) detachRealmForShutdown(*realm);
  s.realms.clear();
  s.globals.clear();

  // Free and empty every live JSValueSlot / ScriptValue, then mark dead.
  while (s.liveHead) releaseSlotNow(*s.liveHead);
  s.shutdown = true;

  for (JSContext* ctx : s.contexts) JS_FreeContext(ctx);
  s.contexts.clear();
  JS_FreeContext(s.utility);
  s.utility = nullptr;
  setInGC(true);
  JS_RunGC(s.rt);
  setInGC(false);

  JSMemoryUsage usage{};
  JS_ComputeMemoryUsage(s.rt, &usage);
  if (s.wrapperCount != 0 || usage.obj_count != 0) {
    LOG(Error) << "js::Runtime::shutdown: " << s.wrapperCount << " live wrappers, " << usage.obj_count
               << " QuickJS objects left";
  }
  CHECK_MSG(s.wrapperCount == 0, "js::Runtime::shutdown: live wrappers remain");
  CHECK_MSG(usage.obj_count == 0, "js::Runtime::shutdown: QuickJS objects remain");
  JS_FreeRuntime(s.rt);
  s.rt = nullptr;
  releaseScriptHooks();
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
