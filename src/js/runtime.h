// js::Runtime: one QuickJS runtime per Page or dedicated worker
// (docs/design/js.md §2, ARCHITECTURE.md §6.8-§6.9).
//
// Public header: no QuickJS types (only the forward declarations below), so
// webapi and browser include it in both the JS-on and the JS-off build
// (no_js.cpp implements it inertly).
//
// The Runtime owns the JSRuntime, the per-runtime class registry, the GC
// policy, the interrupt handler (script time limit), the global -> Realm
// map, the intrusive list of every live JSValueSlot (teardown frees and
// empties each) and the microtask bridge: it installs
// EventLoop::setMicrotaskEnqueuer (every C++ microtask becomes a QuickJS job,
// so C++ and JS microtasks share one FIFO queue, ARCHITECTURE.md §8.3) and
// EventLoop::setMicrotaskRunner (the checkpoint drains JS_ExecutePendingJob).
//
// Threading: construct and use it on the engine thread (64 MB stack): the
// constructor calls JS_UpdateStackTop and JS_SetMaxStackSize(32 MB), so a
// recursion depth of 8000 succeeds and deeper recursion throws RangeError.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

struct JSRuntime;
struct JSContext;

namespace web {
class EventLoop;
class JSValueSlot;
}  // namespace web

namespace web::js {

class Realm;
struct WrapperTypeInfo;

using ClassId = uint32_t;  // == JSClassID

class Runtime {
 public:
  static constexpr size_t kMaxStackSize = 32u * 1024u * 1024u;

  explicit Runtime(EventLoop& loop);
  ~Runtime();  // calls shutdown() if not done
  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  // ARCHITECTURE.md §6.9 step 4: releases realm roots, active lists and owned
  // sets, frees and empties every live JSValueSlot, marks the runtime dead
  // (later slot destructors are no-ops), frees every context, runs JS_RunGC,
  // CHECKs (in Release too) liveWrapperCount() == 0 and a zero QuickJS object
  // count, then JS_FreeRuntime. Idempotent.
  void shutdown();
  bool isShutdown() const;

  ClassId classIdFor(const WrapperTypeInfo& type);  // registers the class on first use
  void runGC();                                     // JS_RunGC after an active-list poll
  bool inGC() const;                                // true inside JS_RunGC / finalizers (hooks are no-ops)
  bool inFinalizer() const;                         // a wrapper finalizer is running (any GC phase)
  void setExecutionTimeLimit(double seconds);       // interrupt handler; 0 = none
  void setMemoryLimit(size_t bytes);                // 0 = none
  Realm* realmForGlobal(const void* globalObject) const;  // the global -> Realm map
  size_t liveWrapperCount() const;                  // WrapperData counter (teardown check)
  size_t contextCount() const;                      // contexts kept alive by a Realm or the Runtime (leak checks)
  size_t memoryUsedBytes() const;                   // QuickJS heap in use (leak checks)
  static Runtime* current();                        // runtime of the running script (main thread: the page's)
  // True while `runtime` names a constructed, not yet destroyed Runtime
  // (slots and WrapperRefs keep untyped runtime pointers; this is their
  // liveness check after teardown).
  static bool isLive(const void* runtime);

  // --- additions (w0-js-bindings) --------------------------------------------------
  EventLoop& eventLoop() const;
  // HTML §8.1.7.4 "perform a microtask checkpoint" for this runtime: runs
  // JS jobs (and the C++ microtasks enqueued as jobs) until none is left.
  void performMicrotaskCheckpoint();
  bool hasPendingMicrotasks() const;
  // Milliseconds since the Unix epoch as seen by Date: the EventLoop's
  // virtual wall clock when virtual time is on, else the real wall clock.
  double wallClockMs() const;
  size_t liveSlotCount() const;
  const std::vector<Realm*>& realms() const;
  // Seconds the most recent Realm took to create (docs/design/js.md §2 step 3).
  double lastRealmCreationSeconds() const;

  // --- additions (js-runtime-gc) ---------------------------------------------------
  // `--deterministic` (js.md §2 step 5): realms created afterwards get a
  // Math.random seeded with a fixed value, so runs repeat exactly.
  void setDeterministic(bool deterministic);
  bool isDeterministic() const;
  // True when the execution time limit stopped a script or a microtask
  // checkpoint since the last call; clears the flag (for script execution
  // to report, e.g. as a ClassicScriptResult field).
  bool consumeInterrupted();
  // Wrappers parked by ensureWrapper() and held until the next microtask
  // checkpoint at depth 0 (a C++ caller that just stored a JS value in a new
  // object can still hand it to script), and the active-list size.
  size_t temporaryRootCount() const;
  size_t activeWrapperCount() const;
  // Subtrees queued by notifyWrapperOwnerChanged() and not yet re-homed.
  size_t pendingRehomingCount() const;

  // --- js module only ------------------------------------------------------------
  JSRuntime* rawRuntime() const;
  // A raw context with no intrinsics, used for runtime-level operations that
  // need a JSContext (job enqueueing, class checks); freed at shutdown.
  JSContext* utilityContext() const;
  void registerContext(JSContext* ctx);                // freed by releaseContext or at shutdown
  void releaseContext(JSContext* ctx);                 // drops the reference registerContext kept
  void registerRealm(Realm& realm, const void* globalObject);
  void unregisterRealm(Realm& realm);
  bool isRealmAlive(const Realm* realm) const;
  void linkSlot(JSValueSlot& slot);
  void unlinkSlot(JSValueSlot& slot);
  void adjustWrapperCount(int delta);
  void setInGC(bool entering);
  void scriptStarted();                               // time-limit clock (outermost script)
  bool shouldInterrupt() const;                       // the interrupt handler's decision
  void enqueueCppMicrotask(std::function<void()> task);  // EventLoop microtask enqueuer
  void runCppMicrotask(int64_t id);                   // the JS job trampoline
  void setLastRealmCreationSeconds(double seconds);
  static Runtime* fromRaw(JSRuntime* rt);
  struct State;  // js/runtime_state.h
  State& state() const { return *state_; }

 private:
  std::unique_ptr<State> state_;
};

}  // namespace web::js
