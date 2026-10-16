// Wrappers (docs/design/js.md §4, ARCHITECTURE.md §6.2-§6.5).
// Owner after wave 0: js-runtime-gc, which implements wrapper creation (toJS
// with the custom-element prototype, owned sets, [SameObject] slots,
// unforgeables, the active list), ensureWrapper and deferred re-homing.
// Wave 0 provides the type lookups, the class callbacks and inert stubs.
#if CPP_HTML_ENABLE_JS

#include "js/wrapper.h"

#include "js/gc.h"

namespace web::js {

const WrapperTypeInfo* wrapperTypeInfoFor(const ScriptWrappable& object) {
  for (const WrapperTypeKey* key = object.wrapperTypeKey(); key; key = key->fallback) {
    if (key->info) return static_cast<const WrapperTypeInfo*>(key->info);
  }
  return nullptr;
}

bool inheritsFrom(const WrapperTypeInfo* type, const WrapperTypeInfo* base) {
  for (; type; type = type->parent) {
    if (type == base) return true;
  }
  return false;
}

WrapperData* wrapperDataOf(JSValueConst value) {
  if (!JS_IsObject(value)) return nullptr;
  JSClassID id = 0;
  void* opaque = JS_GetAnyOpaque(value, &id);
  // Only classes registered by Runtime::classIdFor carry WrapperData (built-in
  // classes, such as the realm's global, carry none).
  return opaque && isWrapperClassId(id) ? static_cast<WrapperData*>(opaque) : nullptr;
}

ScriptWrappable* unwrapChecked(JSContext* ctx, JSValueConst value, const WrapperTypeInfo* expected,
                               const char* interfaceName, ExceptionState& es) {
  WrapperData* data = wrapperDataOf(value);
  if (data && expected && inheritsFrom(data->type, expected)) return data->object;
  es.throwTypeError(String::fromUtf8(std::string("parameter is not of type '") +
                                     (expected ? expected->interfaceName : interfaceName) + "'"));
  return nullptr;
}

JSValue toJS(Realm& realm, ScriptWrappable* object) {
  if (!object) return JS_NULL;
  if (void* existing = object->wrapperObject()) return JS_DupValue(context(realm), JS_MKPTR(JS_TAG_OBJECT, existing));
  // Wrapper creation is js-runtime-gc's (no generated interfaces exist in
  // wave 0): neutral value.
  return JS_UNDEFINED;
}

void ensureWrapper(ScriptWrappable&) {}

void queueRehoming(ScriptWrappable&) {}

void applyPendingRehoming(Runtime&) {}

// js.md §4 finalizer, steps 1-5. WrapperData is allocated with js_malloc_rt
// (size includes type->sameObjectSlotCount trailing JSValues).
void wrapperFinalizer(JSRuntime* rt, JSValueConst value) {
  WrapperData* data = wrapperDataOf(value);
  if (!data) return;
  Runtime* runtime = Runtime::fromRaw(rt);
  if (runtime) runtime->setInGC(true);
  if (data->object) {
    ReleasingTracer releasing;
    data->object->traceJS(releasing);
  }
  for (JSValue owned : data->ownedWrappers) JS_FreeValueRT(rt, owned);
  data->ownedWrappers.clear();
  for (uint8_t i = 0; data->type && i < data->type->sameObjectSlotCount; ++i) JS_FreeValueRT(rt, data->sameObjectSlots[i]);
  JS_FreeValueRT(rt, data->ownerWrapper);
  if (data->object) data->object->setWrapperObject(nullptr);
  RefCountedBase* ref = data->ref;
  data->~WrapperData();
  js_free_rt(rt, data);
  if (runtime) runtime->adjustWrapperCount(-1);
  if (ref) ref->deref();
  if (runtime) runtime->setInGC(false);
}

// js.md §4 gc_mark rule (exact).
void wrapperGCMark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc) {
  WrapperData* data = wrapperDataOf(value);
  if (!data) return;
  JS_MarkValue(rt, data->ownerWrapper, markFunc);
  for (JSValue owned : data->ownedWrappers) JS_MarkValue(rt, owned, markFunc);
  for (uint8_t i = 0; data->type && i < data->type->sameObjectSlotCount; ++i)
    JS_MarkValue(rt, data->sameObjectSlots[i], markFunc);
  if (data->object) {
    MarkingTracer marking(rt, markFunc);
    data->object->traceJS(marking);
  }
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
