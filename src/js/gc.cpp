// GC support and the ScriptHooks js installs (docs/design/js.md §3-§4,
// ARCHITECTURE.md §6.3-§6.5). Owner: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/gc.h"

#include <cstring>

#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"
#include "js/wrapper.h"

namespace web::js {

namespace {

RuntimeScriptHooks* g_hooks = nullptr;
int g_hookUsers = 0;

Runtime* slotRuntime(const JSValueSlot& slot) { return static_cast<Runtime*>(slot.runtime()); }

void storeValue(JSValueSlot& slot, JSValue v) { std::memcpy(slot.valueStorage(), &v, sizeof(JSValue)); }

void emptySlot(JSValueSlot& slot) {
  std::memset(slot.valueStorage(), 0, JSValueSlot::kValueSize);
  slot.setRuntime(nullptr);
  slot.linkPrev = slot.linkNext = nullptr;
}

bool usable(Runtime* rt) { return Runtime::isLive(rt) && !rt->isShutdown(); }

}  // namespace

// --- slot plumbing ---------------------------------------------------------------------

void writeSlot(JSValueSlot& slot, Runtime& runtime, JSValue value) {
  storeValue(slot, value);
  slot.setRuntime(&runtime);
  runtime.linkSlot(slot);
}

void releaseSlotNow(JSValueSlot& slot) {
  if (slot.isEmpty()) return;
  Runtime* rt = slotRuntime(slot);
  JSValue v = raw(slot);
  // Empty the slot before freeing its value: the free can run the finalizer of the wrapper that owns this very
  // slot (a listener closure that refers back to its own target), whose traceJS releases the slot again.
  if (usable(rt)) rt->unlinkSlot(slot);
  emptySlot(slot);
  if (usable(rt)) JS_FreeValueRT(rt->rawRuntime(), v);
}

void releaseWrapperRefNow(WrapperRefBase& ref) {
  if (!ref.heldWrapper()) return;
  auto* rt = static_cast<Runtime*>(ref.runtime());
  void* wrapper = ref.heldWrapper();
  // Clear the reference before freeing the wrapper (re-entrant finalizers, see releaseSlotNow).
  ref.setHeldWrapper(nullptr);
  ref.setRuntime(nullptr);
  if (usable(rt)) {
    rt->state().heldWrapperRefs.erase(&ref);
    JS_FreeValueRT(rt->rawRuntime(), JS_MKPTR(JS_TAG_OBJECT, wrapper));
  }
}

// --- tracers ---------------------------------------------------------------------------

// ARCHITECTURE.md §6.3 rule (4): a reported slot is a counted reference the
// object holds. A value of another runtime (a worker's) is never marked with
// this runtime's mark function.
void MarkingTracer::trace(const JSValueSlot& slot) {
  if (slot.isEmpty() || slotRuntime(slot) != Runtime::fromRaw(rt_)) return;
  JS_MarkValue(rt_, raw(slot), markFunc_);
}

void MarkingTracer::trace(const WrapperRefBase& ref) {
  if (!ref.heldWrapper() || ref.runtime() != Runtime::fromRaw(rt_)) return;
  JS_MarkValue(rt_, JS_MKPTR(JS_TAG_OBJECT, ref.heldWrapper()), markFunc_);
}

void ReleasingTracer::trace(const JSValueSlot& slot) { releaseSlotNow(const_cast<JSValueSlot&>(slot)); }

void ReleasingTracer::trace(const WrapperRefBase& ref) { releaseWrapperRefNow(const_cast<WrapperRefBase&>(ref)); }

// --- hooks -----------------------------------------------------------------------------

void RuntimeScriptHooks::wrapperOwnerChanged(ScriptWrappable& subtreeRoot) { queueRehoming(subtreeRoot); }

void RuntimeScriptHooks::copySlot(JSValueSlot& to, const JSValueSlot& from) {
  Runtime* rt = slotRuntime(from);
  if (!usable(rt)) return;
  JSValue v = raw(from);
  // Inside a finalizer an object value may belong to the cycle being freed:
  // a new count on it would dangle once the cycle is gone (gc.h).
  if (rt->inFinalizer() && JS_VALUE_HAS_REF_COUNT(v) && JS_IsObject(v)) return;
  writeSlot(to, *rt, JS_DupValueRT(rt->rawRuntime(), v));
}

void RuntimeScriptHooks::moveSlot(JSValueSlot& to, JSValueSlot& from) {
  Runtime* rt = slotRuntime(from);
  if (!usable(rt)) {
    emptySlot(from);  // a dead runtime's value is gone: both stay empty
    return;
  }
  JSValue v = raw(from);
  rt->unlinkSlot(from);
  emptySlot(from);
  writeSlot(to, *rt, v);
}

void RuntimeScriptHooks::freeSlot(JSValueSlot& slot) {
  Runtime* rt = slotRuntime(slot);
  if (!usable(rt)) return;
  rt->unlinkSlot(slot);
  JS_FreeValueRT(rt->rawRuntime(), raw(slot));
  // JSValueSlot::clear() empties the storage.
  slot.linkPrev = slot.linkNext = nullptr;
}

void RuntimeScriptHooks::dupWrapperRef(WrapperRefBase& ref) {
  ScriptWrappable* target = ref.targetWrappable();
  if (!target || !target->wrapperObject()) return;
  JSValue wrapper = JS_MKPTR(JS_TAG_OBJECT, target->wrapperObject());
  WrapperData* data = wrapperDataOf(wrapper);
  if (!data) return;
  Realm* realm = liveRealm(data->relevantRealm, data->realmSerial);
  Runtime* rt = realm ? &realm->runtime() : Runtime::current();
  if (!usable(rt) || rt->inFinalizer() || rt->inGC()) return;
  JS_DupValueRT(rt->rawRuntime(), wrapper);
  ref.setHeldWrapper(target->wrapperObject());
  ref.setRuntime(rt);
  rt->state().heldWrapperRefs.insert(&ref);
}

void RuntimeScriptHooks::freeWrapperRef(WrapperRefBase& ref) { releaseWrapperRefNow(ref); }

void RuntimeScriptHooks::pendingActivityChanged(ScriptWrappable& object) { pollActiveObject(object); }

void retainScriptHooks() {
  if (g_hookUsers++ == 0) {
    g_hooks = new RuntimeScriptHooks();
    setScriptHooks(g_hooks);
  }
}

void releaseScriptHooks() {
  if (g_hookUsers <= 0) return;
  if (--g_hookUsers == 0) {
    setScriptHooks(nullptr);
    delete g_hooks;
    g_hooks = nullptr;
  }
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
