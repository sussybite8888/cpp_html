// GC support: JSTracer implementations and the ScriptHooks js installs
// (docs/design/js.md §3-§4, ARCHITECTURE.md §6.3-§6.5). Internal header.
//
// ScriptHooks::inGC() deliberately answers false: base's JSValueSlot::clear()
// and WrapperRef::retarget() then always call freeSlot / freeWrapperRef,
// which unlink and free (JS_FreeValueRT is legal in every QuickJS GC phase:
// objects reaching zero are queued, never freed re-entrantly). The hooks
// themselves refuse what is unsafe while a GC or a wrapper finalizer runs:
// dup'ing an object (it may be part of the cycle being freed), queueing a
// re-homing move or polling activity. A slot destroyed by a destructor that
// a finalizer triggered is therefore unlinked and freed, never left as a
// dangling link in the Runtime's live list.
#pragma once

#include "base/script_wrappable.h"
#include "js/quickjs_interop.h"

namespace web::js {

// Marks every reported slot and WrapperRef of the marking runtime (gc_mark
// rule: each is a counted reference held by the reporting object).
class MarkingTracer final : public JSTracer {
 public:
  MarkingTracer(JSRuntime* rt, JS_MarkFunc* markFunc) : rt_(rt), markFunc_(markFunc) {}
  void trace(const JSValueSlot& slot) override;
  void trace(const WrapperRefBase& ref) override;

 private:
  JSRuntime* rt_;
  JS_MarkFunc* markFunc_;
};

// Frees and empties every reported slot and WrapperRef; used first by the
// wrapper finalizer.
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
  bool inGC() const override { return false; }
};

// Reference-counted installation: the first Runtime installs the hooks, the
// last one to shut down restores the no-op defaults.
void retainScriptHooks();
void releaseScriptHooks();

// Frees the slot's value, unlinks it and leaves it empty (releasing tracer,
// Runtime::shutdown).
void releaseSlotNow(JSValueSlot& slot);
// Frees the WrapperRef's held wrapper count and forgets it.
void releaseWrapperRefNow(WrapperRefBase& ref);
// Writes `value` (ownership taken) into the empty `slot` and links it.
void writeSlot(JSValueSlot& slot, Runtime& runtime, JSValue value);

}  // namespace web::js
