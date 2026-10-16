// GC support and the ScriptHooks js installs (docs/design/js.md §3-§4,
// ARCHITECTURE.md §6.3-§6.5). Owner after wave 0: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/gc.h"

#include <cstring>

#include "js/runtime.h"
#include "js/wrapper.h"

namespace web::js {

namespace {

RuntimeScriptHooks* g_hooks = nullptr;
int g_hookUsers = 0;
int g_gcDepth = 0;  // any runtime inside JS_RunGC or a wrapper finalizer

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
  if (usable(rt)) {
    rt->unlinkSlot(slot);
    if (rt->rawRuntime()) JS_FreeValueRT(rt->rawRuntime(), v);
  }
  emptySlot(slot);
}

// --- tracers ---------------------------------------------------------------------------

void MarkingTracer::trace(const JSValueSlot& slot) {
  if (!slot.isEmpty()) JS_MarkValue(rt_, raw(slot), markFunc_);
}

void MarkingTracer::trace(const WrapperRefBase& ref) {
  if (ref.heldWrapper()) JS_MarkValue(rt_, JS_MKPTR(JS_TAG_OBJECT, ref.heldWrapper()), markFunc_);
}

void ReleasingTracer::trace(const JSValueSlot& slot) { releaseSlotNow(const_cast<JSValueSlot&>(slot)); }

void ReleasingTracer::trace(const WrapperRefBase& ref) {
  auto& r = const_cast<WrapperRefBase&>(ref);
  if (!r.heldWrapper()) return;
  auto* rt = static_cast<Runtime*>(r.runtime());
  if (usable(rt)) JS_FreeValueRT(rt->rawRuntime(), JS_MKPTR(JS_TAG_OBJECT, r.heldWrapper()));
  r.setHeldWrapper(nullptr);
  r.setRuntime(nullptr);
}

// --- hooks -----------------------------------------------------------------------------

void RuntimeScriptHooks::wrapperOwnerChanged(ScriptWrappable& subtreeRoot) { queueRehoming(subtreeRoot); }

void RuntimeScriptHooks::copySlot(JSValueSlot& to, const JSValueSlot& from) {
  Runtime* rt = slotRuntime(from);
  if (!usable(rt)) return;
  writeSlot(to, *rt, JS_DupValueRT(rt->rawRuntime(), raw(from)));
}

void RuntimeScriptHooks::moveSlot(JSValueSlot& to, JSValueSlot& from) {
  Runtime* rt = slotRuntime(from);
  if (!usable(rt)) {
    ScriptHooks::moveSlot(to, from);
    to.linkPrev = to.linkNext = nullptr;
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
  if (!data || !data->relevantRealm) return;
  Runtime& rt = data->relevantRealm->runtime();
  if (rt.isShutdown()) return;
  JS_DupValueRT(rt.rawRuntime(), wrapper);
  ref.setHeldWrapper(target->wrapperObject());
  ref.setRuntime(&rt);
}

void RuntimeScriptHooks::freeWrapperRef(WrapperRefBase& ref) {
  auto* rt = static_cast<Runtime*>(ref.runtime());
  if (!usable(rt) || !ref.heldWrapper()) return;
  JS_FreeValueRT(rt->rawRuntime(), JS_MKPTR(JS_TAG_OBJECT, ref.heldWrapper()));
}

void RuntimeScriptHooks::pendingActivityChanged(ScriptWrappable&) {
  // The active list is polled after every task and before GC (js-runtime-gc);
  // the hint needs no work until then.
}

bool RuntimeScriptHooks::inGC() const { return g_gcDepth > 0; }

void noteGCDepth(int delta) { g_gcDepth += delta; }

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

// --- active list -----------------------------------------------------------------------

void ActiveList::add(JSContext*, JSValueConst wrapper) { entries_.push_back({wrapper, JS_UNDEFINED}); }

void ActiveList::poll(JSRuntime* rt) {
  // ARCHITECTURE.md §6.5: hold (counted, unreported) while the object has
  // pending activity, release otherwise. Entries whose wrapper is gone are
  // removed by the wrapper finalizer (js-runtime-gc).
  for (Entry& e : entries_) {
    WrapperData* data = wrapperDataOf(e.wrapper);
    bool active = data && data->object && data->object->hasPendingActivity();
    if (active && JS_IsUndefined(e.held)) {
      e.held = JS_DupValueRT(rt, e.wrapper);
    } else if (!active && !JS_IsUndefined(e.held)) {
      JS_FreeValueRT(rt, e.held);
      e.held = JS_UNDEFINED;
    }
  }
}

void ActiveList::clear(JSRuntime* rt) {
  for (Entry& e : entries_) {
    if (!JS_IsUndefined(e.held) && rt) JS_FreeValueRT(rt, e.held);
  }
  entries_.clear();
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
