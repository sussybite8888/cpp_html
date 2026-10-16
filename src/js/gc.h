// GC support: JSTracer implementations, the ScriptHooks js installs and the
// active (pending-activity) list (docs/design/js.md §4, ARCHITECTURE.md
// §6.3-§6.5). Internal header.
//
// Real in wave 0: the slot hooks (copy/move/free with the per-Runtime live
// list), the marking and releasing tracers and inGC(). The WrapperRef hooks,
// re-homing and the active-list poll are js-runtime-gc's.
#pragma once

#include <vector>

#include "base/script_wrappable.h"
#include "js/quickjs_interop.h"

namespace web::js {

// Marks every reported slot and WrapperRef (gc_mark rule: each is a counted
// reference held by the reporting object).
class MarkingTracer final : public JSTracer {
 public:
  MarkingTracer(JSRuntime* rt, JS_MarkFunc* markFunc) : rt_(rt), markFunc_(markFunc) {}
  void trace(const JSValueSlot& slot) override;
  void trace(const WrapperRefBase& ref) override;

 private:
  JSRuntime* rt_;
  JS_MarkFunc* markFunc_;
};

// Frees and empties every reported slot and WrapperRef (legal during
// JS_GC_PHASE_REMOVE_CYCLES); used first by the wrapper finalizer.
class ReleasingTracer final : public JSTracer {
 public:
  void trace(const JSValueSlot& slot) override;
  void trace(const WrapperRefBase& ref) override;
};

// The ScriptHooks implementation (installed while any Runtime exists).
class RuntimeScriptHooks final : public ScriptHooks {
 public:
  void wrapperOwnerChanged(ScriptWrappable& subtreeRoot) override;
  void copySlot(JSValueSlot& to, const JSValueSlot& from) override;
  void moveSlot(JSValueSlot& to, JSValueSlot& from) override;
  void freeSlot(JSValueSlot& slot) override;
  void dupWrapperRef(WrapperRefBase& ref) override;
  void freeWrapperRef(WrapperRefBase& ref) override;
  void pendingActivityChanged(ScriptWrappable& object) override;
  bool inGC() const override;
};

// Reference-counted installation: the first Runtime installs the hooks, the
// last one to shut down restores the no-op defaults.
void retainScriptHooks();
void releaseScriptHooks();
// Runtime::setInGC bookkeeping behind ScriptHooks::inGC().
void noteGCDepth(int delta);

// Frees the slot's value, unlinks it and leaves it empty, bypassing the
// inGC() short-cut of JSValueSlot::clear (used by the releasing tracer and by
// Runtime::shutdown).
void releaseSlotNow(JSValueSlot& slot);
// Writes `value` (ownership taken) into the empty `slot` and links it.
void writeSlot(JSValueSlot& slot, Runtime& runtime, JSValue value);

// Per-realm list of wrappers whose class sets mayHavePendingActivity()
// (ARCHITECTURE.md §6.5): after every task and before every GC each entry is
// polled and held (a counted, unreported root) or released.
class ActiveList {
 public:
  void add(JSContext* ctx, JSValueConst wrapper);
  void poll(JSRuntime* rt);
  void clear(JSRuntime* rt);
  size_t size() const { return entries_.size(); }

 private:
  struct Entry {
    JSValue wrapper;  // weak (uncounted) pointer to the wrapper object
    JSValue held;     // counted while hasPendingActivity()
  };
  std::vector<Entry> entries_;
};

}  // namespace web::js
