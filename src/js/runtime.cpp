// js::Runtime (docs/design/js.md §2, ARCHITECTURE.md §6.5, §6.8-§6.9, §8.3).
// Owner: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/runtime.h"

#include <pthread.h>

#include <algorithm>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "base/assert.h"
#include "base/event_loop.h"
#include "base/log.h"
#include "base/time.h"
#include "js/exceptions.h"
#include "js/gc.h"
#include "js/promise_bridge.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/state.h"
#include "js/wrapper.h"

namespace web::js {

void detachRealmForShutdown(Realm& realm);  // realm.cpp
void installPromiseBridgeType();            // promise_bridge.cpp

namespace {

std::vector<Runtime*>& liveRuntimes() {
  static auto* runtimes = new std::vector<Runtime*>();
  return *runtimes;
}

// --- process-wide class ids ----------------------------------------------------------
// QuickJS-ng allocates class ids per runtime (rt->js_class_id_alloc,
// quickjs.c:4162), so ids cached across runtimes collide. js instead hands
// out ids from one process-wide counter starting far above anything QuickJS
// allocates for itself, and registers the same id in every runtime
// (JS_NewClass accepts any unused id, growing class_array). wrapperDataOf()
// can then recognise wrapper classes without knowing the runtime.
constexpr JSClassID kFirstClassId = 256;
constexpr JSClassID kMaxClassId = 60000;  // JS_NewClass1 refuses ids >= 1 << 16

struct ClassRegistry {
  std::mutex mutex;
  std::unordered_map<const void*, JSClassID> ids;
  std::vector<bool> isWrapper;  // indexed by id - kFirstClassId
  JSClassID next = kFirstClassId;
};

ClassRegistry& classRegistry() {
  static auto* registry = new ClassRegistry();
  return *registry;
}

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

// Upper bound on jobs run while discarding a checkpoint that exceeded the
// time limit (every job is interrupted at its next poll).
constexpr int kDiscardJobBudget = 200000;

}  // namespace

JSClassID processClassId(const void* key, bool isWrapper) {
  ClassRegistry& r = classRegistry();
  std::lock_guard<std::mutex> lock(r.mutex);
  auto it = r.ids.find(key);
  if (it != r.ids.end()) return it->second;
  if (r.next >= kMaxClassId) return 0;
  JSClassID id = r.next++;
  r.ids.emplace(key, id);
  r.isWrapper.push_back(isWrapper);
  return id;
}

bool isWrapperClassId(JSClassID id) {
  if (id < kFirstClassId) return false;
  ClassRegistry& r = classRegistry();
  std::lock_guard<std::mutex> lock(r.mutex);
  size_t i = id - kFirstClassId;
  return i < r.isWrapper.size() && r.isWrapper[i];
}

JSClassID internalClassId(JSRuntime* rt, const void* key, const JSClassDef& def) {
  JSClassID id = processClassId(key, false);
  if (id == 0) return 0;
  if (!JS_IsRegisteredClass(rt, id) && JS_NewClass(rt, id, &def) < 0) return 0;
  return id;
}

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
  installPromiseBridgeType();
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
size_t Runtime::contextCount() const { return state_->contexts.size(); }
size_t Runtime::memoryUsedBytes() const {
  JSMemoryUsage usage;
  JS_ComputeMemoryUsage(state_->rt, &usage);
  return usage.malloc_size > 0 ? static_cast<size_t>(usage.malloc_size) : 0;
}
bool Runtime::inGC() const { return state_->gcDepth > 0 || state_->finalizerDepth > 0; }
bool Runtime::inFinalizer() const { return state_->finalizerDepth > 0; }
double Runtime::lastRealmCreationSeconds() const { return state_->lastRealmCreation; }
void Runtime::setLastRealmCreationSeconds(double seconds) { state_->lastRealmCreation = seconds; }
void Runtime::setDeterministic(bool deterministic) { state_->deterministic = deterministic; }
bool Runtime::isDeterministic() const { return state_->deterministic; }
size_t Runtime::temporaryRootCount() const { return state_->temporaryRoots.size(); }
size_t Runtime::pendingRehomingCount() const { return state_->pendingRehoming.size(); }

size_t Runtime::activeWrapperCount() const { return state_->active.size(); }

bool Runtime::consumeInterrupted() {
  bool was = state_->interrupted;
  state_->interrupted = false;
  return was;
}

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

void Runtime::setInGC(bool entering) { state_->gcDepth += entering ? 1 : -1; }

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

// The reference registerContext() kept goes when the Realm does, so that a navigated-away page's context (intrinsics, prototypes,
// global) is collected with its objects instead of living to shutdown. Other references (function objects of that realm that
// another realm still holds) keep the context alive on their own.
void Runtime::releaseContext(JSContext* ctx) {
  auto& contexts = state_->contexts;
  auto it = std::find(contexts.begin(), contexts.end(), ctx);
  if (it == contexts.end()) return;
  contexts.erase(it);
  JS_FreeContext(ctx);
}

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
  JSClassID id = processClassId(&type, true);
  if (id == 0) return 0;
  if (JS_IsRegisteredClass(s.rt, id)) return id;
  registerWrapperTypeInfo(type);
  JSClassDef def{};
  def.class_name = type.interfaceName;
  def.finalizer = wrapperFinalizer;
  def.gc_mark = wrapperGCMark;
  def.call = type.call;
  def.exotic = const_cast<JSClassExoticMethods*>(type.exotic);
  if (JS_NewClass(s.rt, id, &def) < 0) return 0;
  return id;
}

// --- atoms (js.md §5: the exotic layer never converts an atom per access) -------------

AtomEntry atomEntry(JSContext* ctx, JSAtom atom) {
  Runtime::State& s = runtimeFor(ctx)->state();
  auto it = s.atoms.find(atom);
  if (it != s.atoms.end()) return it->second;
  constexpr size_t kMaxAtoms = 8192;
  if (s.atoms.size() >= kMaxAtoms) {
    for (auto& e : s.atoms) JS_FreeAtomRT(s.rt, e.first);
    s.atoms.clear();
  }
  AtomEntry entry;
  // QuickJS stores array indices below 2^31 as tagged-int atoms
  // (JS_ATOM_TAG_INT, quickjs.c:3147): the numeric fast path.
  constexpr JSAtom kTagInt = 1u << 31;
  if (atom & kTagInt) {
    entry.isString = true;
    entry.isArrayIndex = true;
    entry.index = atom & ~kTagInt;
    entry.name = AtomicString(String::number(static_cast<unsigned>(entry.index)));
  } else {
    JSValue v = JS_AtomToValue(ctx, atom);
    if (JS_IsString(v)) {
      entry.isString = true;
      std::optional<String> text = toStringValue(ctx, v);
      if (text) entry.name = AtomicString(*text);
      // WebIDL §3.9 "array index": ToString(ToUint32(P)) is P and below 2^32 - 1.
      const String& n = entry.name.string();
      if (!n.isEmpty() && n.length() <= 10 && (n.length() == 1 || n[0] != u'0')) {
        uint64_t value = 0;
        bool digits = true;
        for (char16_t c : n.view()) {
          if (c < u'0' || c > u'9') {
            digits = false;
            break;
          }
          value = value * 10 + (c - u'0');
        }
        if (digits && value < 0xffffffffull) {
          entry.isArrayIndex = true;
          entry.index = static_cast<uint32_t>(value);
        }
      }
    } else if (JS_IsException(v)) {
      JS_FreeValue(ctx, JS_GetException(ctx));
    }
    JS_FreeValue(ctx, v);
  }
  JS_DupAtom(ctx, atom);
  return s.atoms.emplace(atom, std::move(entry)).first->second;
}

// --- GC, limits ------------------------------------------------------------------------

void Runtime::runGC() {
  State& s = *state_;
  if (s.shutdown || inGC()) return;
  // Safe point: pending moves first (a collection never sees a half-moved
  // tree), then the pre-GC active-list poll (ARCHITECTURE.md §6.5).
  applyPendingRehoming(*this);
  pollActiveList(*this);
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
  State& s = *state_;
  bool stop = s.interruptAll;
  // ARCHITECTURE.md §6.8: the per-task script time limit (headless 10 s)
  // covers a script and, separately, a whole microtask checkpoint.
  if (!stop && s.timeLimit > 0) {
    double now = monotonicNow();
    if (Realm::executionContextDepth() > 0 && now - s.scriptStart > s.timeLimit) stop = true;
    if (s.inCheckpoint && now - s.checkpointStart > s.timeLimit) stop = true;
  }
  if (stop && !s.interruptAll) s.interrupted = true;
  return stop;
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

// HTML §8.1.7.4 "perform a microtask checkpoint": run every queued
// microtask, then (at depth 0, i.e. after a task) the post-task bookkeeping
// of ARCHITECTURE.md §6.5: poll the active list, drop ensureWrapper holds.
void Runtime::performMicrotaskCheckpoint() {
  State& s = *state_;
  if (s.shutdown || s.inCheckpoint) return;
  s.inCheckpoint = true;
  s.checkpointStart = monotonicNow();
  applyPendingRehoming(*this);
  bool timedOut = false;
  for (;;) {
    // HTML "HostEnqueuePromiseJob(job, realm)" (JavaScript host hooks): a
    // job runs between "prepare to run script" and "clean up after running
    // script" with the job's realm, so Realm::current() / entry() are set
    // inside promise reactions and the per-script time limit restarts for
    // each job. C++ microtasks (the utility context) run without a realm.
    std::optional<Realm::Scope> scope;
    if (Realm* jobRealm = realmFor(JS_GetPendingJobContext(s.rt)); jobRealm && jobRealm->isAlive())
      scope.emplace(*jobRealm);
    JSContext* jobContext = nullptr;
    int r = JS_ExecutePendingJob(s.rt, &jobContext);
    if (r == 0) break;
    if (r < 0 && jobContext) {
      JSValue exception = JS_GetException(jobContext);
      if (JS_IsUncatchableError(exception) && s.interrupted) {
        // The time limit hit the checkpoint as a whole (`function f() {
        // Promise.resolve().then(f) } f()` never empties the queue):
        // terminate like "page unresponsive" by discarding the queue.
        timedOut = true;
        JS_FreeValue(jobContext, exception);
        break;
      }
      reportException(jobContext, exception);
      JS_FreeValue(jobContext, exception);
    }
  }
  if (timedOut) {
    s.interruptAll = true;
    for (int i = 0; i < kDiscardJobBudget && JS_IsJobPending(s.rt); ++i) {
      JSContext* jobContext = nullptr;
      if (JS_ExecutePendingJob(s.rt, &jobContext) < 0 && jobContext)
        JS_FreeValue(jobContext, JS_GetException(jobContext));
    }
    s.interruptAll = false;
    s.interrupted = true;
    LOG(Error) << "js: a microtask checkpoint exceeded the script time limit; pending microtasks were discarded";
  }
  s.inCheckpoint = false;
  if (Realm::executionContextDepth() == 0) {
    applyPendingRehoming(*this);
    pollActiveList(*this);
    releaseTemporaryRoots(*this);
  }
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

  // Pending moves (they hold C++ references), active-list holds, ensureWrapper
  // holds; then the realms' roots, prototype caches and global references.
  s.pendingRehoming.clear();
  if (s.gcThresholdSaved) JS_SetGCThreshold(s.rt, s.savedGCThreshold);
  s.gcThresholdSaved = false;
  clearActiveList(*this, nullptr);
  releaseTemporaryRoots(*this);
  std::vector<Realm*> realms = s.realms;
  for (Realm* realm : realms) detachRealmForShutdown(*realm);
  s.realms.clear();
  s.globals.clear();

  // Free and empty every live JSValueSlot / ScriptValue and every WrapperRef
  // count held by C++ objects that outlive the runtime, then mark dead.
  while (s.liveHead) releaseSlotNow(*s.liveHead);
  while (!s.heldWrapperRefs.empty()) releaseWrapperRefNow(**s.heldWrapperRefs.begin());
  for (auto& e : s.atoms) JS_FreeAtomRT(s.rt, e.first);
  s.atoms.clear();
  for (auto& e : s.wellKnownSymbols) JS_FreeAtomRT(s.rt, e.second);
  s.wellKnownSymbols.clear();
  clearPrototypeCache(*this);
  if (s.promiseHolderAtom) JS_FreeAtomRT(s.rt, s.promiseHolderAtom);
  s.promiseHolderAtom = 0;
  if (s.globalMarkerAtom) JS_FreeAtomRT(s.rt, s.globalMarkerAtom);
  s.globalMarkerAtom = 0;
  s.shutdown = true;

  for (JSContext* ctx : s.contexts) JS_FreeContext(ctx);
  s.contexts.clear();
  JS_FreeContext(s.utility);
  s.utility = nullptr;
  // The owned sets: every remaining wrapper is only part of owner <-> owned
  // cycles now, which this collection frees (finalizers drop the C++ refs).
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
