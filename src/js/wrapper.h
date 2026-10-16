// Wrappers: WrapperTypeInfo, WrapperData, toJS/fromJS, ensureWrapper
// (docs/design/js.md §4, ARCHITECTURE.md §6.2-§6.5). Internal header.
//
// - Type dispatch: toJS reads object->wrapperTypeKey()->info (following
//   `fallback` keys of DEFINE_WRAPPERTYPEINFO_AS classes); for elements it
//   first asks dom::Element::customElementDefinition() for the definition's
//   prototype. fromJS<T> checks the WrapperTypeInfo parent chain and converts
//   with type->toNative.
// - gc_mark marks exactly: ownerWrapper, every ownedWrappers entry, every
//   sameObjectSlots entry, and every JSValueSlot / WrapperRef reported by
//   object->traceJS(markingTracer). Each is a counted reference.
// - Finalizer: (1) object->traceJS(releasingTracer); (2) free ownedWrappers and
//   sameObjectSlots; (3) free ownerWrapper (a null opaque means the owner was
//   finalized first); (4) object->setWrapperObject(nullptr); (5) ref->deref().
//   Finalizers never call toJS, ensureWrapper, dispatch events or run
//   microtasks.
// - Re-homing (notifyWrapperOwnerChanged) only queues the moved subtree root;
//   applyPendingRehoming() runs at safe points.
//
// Wave 0 (w0-js-bindings): declarations, the class finalizer/gc_mark used by
// Runtime::classIdFor, and stubs for wrapper creation (js-runtime-gc).
#pragma once

#include <cstdint>
#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "js/quickjs_interop.h"

namespace web::js {

class SerializedReader;
class SerializedWriter;
class TransferWriter;

struct SerializableOps {  // [Serializable] / [Transferable] (js.md §8)
  bool (*serialize)(ScriptWrappable&, SerializedWriter&, ExceptionState&);
  RefPtr<RefCountedBase> (*deserialize)(Realm&, SerializedReader&, ExceptionState&);
  bool (*transfer)(ScriptWrappable&, TransferWriter&, ExceptionState&);  // null when not transferable
};

enum ExposureBits : uint32_t { kExposedWindow = 1, kExposedDedicatedWorker = 2 };

struct WrapperTypeInfo {
  const char* interfaceName;
  const WrapperTypeInfo* parent;
  void (*installPrototype)(Realm&, JSValue prototype);    // generated: attributes, operations, constants
  void (*installInterface)(Realm&, JSValue global);       // generated: constructor, statics, constants
  void (*installUnforgeable)(Realm&, JSValue instance);   // [LegacyUnforgeable] own properties, on wrapper creation
  ScriptWrappable* (*toNative)(void* opaque);             // generated static_cast for fromJS
  const JSClassExoticMethods* exotic;                     // named/indexed properties, legacy platform objects
  JSClassCall* call;                                      // callable wrappers (HTMLAllCollection)
  uint32_t exposureMask;                                  // ExposureBits
  uint8_t sameObjectSlotCount;                            // [SameObject] attribute caches
  const SerializableOps* serializable;
  bool isNode;                  // owner is the shadow-including root; participates in re-homing
  bool isGlobal;                // Window / WorkerGlobalScope interfaces (this-conversion uses the global map)
  bool isLegacyPlatformObject;  // has exotic methods (named/indexed getters)
  bool isActive;                // class sets mayHavePendingActivity(): register wrappers in the active list
};

struct WrapperData {
  ScriptWrappable* object;
  RefCountedBase* ref;  // one strong reference, released by the finalizer
  const WrapperTypeInfo* type;
  Realm* relevantRealm;
  JSValue ownerWrapper;                // counted; JS_UNDEFINED when self-owned
  std::vector<JSValue> ownedWrappers;  // counted references to the wrappers this object owns
  JSValue sameObjectSlots[];           // type->sameObjectSlotCount counted values (flexible member)
};

// Identity-preserving; dispatches on object->wrapperTypeKey(). Null -> JS null.
// Returns a new reference.
JSValue toJS(Realm& realm, ScriptWrappable* object);
void ensureWrapper(ScriptWrappable& object);

// The WrapperTypeInfo the registry recorded for `object`'s key (following
// fallback keys), or null before bindings::initialize().
const WrapperTypeInfo* wrapperTypeInfoFor(const ScriptWrappable& object);
// True when `type` is `base` or inherits from it.
bool inheritsFrom(const WrapperTypeInfo* type, const WrapperTypeInfo* base);
// The WrapperData of a wrapper object, or null for any other value.
WrapperData* wrapperDataOf(JSValueConst value);
// fromJS core: the native object if `value` is a wrapper of `expected` (or a
// subtype); otherwise records a TypeError and returns null.
ScriptWrappable* unwrapChecked(JSContext* ctx, JSValueConst value, const WrapperTypeInfo* expected,
                               const char* interfaceName, ExceptionState& es);

template <class T>
T* fromJS(JSContext* ctx, JSValueConst value, ExceptionState& es) {  // TypeError on mismatch
  const auto* expected = static_cast<const WrapperTypeInfo*>(T::kWrapperTypeKey.info);
  return static_cast<T*>(unwrapChecked(ctx, value, expected, T::kWrapperTypeKey.cppName, es));
}
template <class T>
T* fromJSNullable(JSContext* ctx, JSValueConst value, ExceptionState& es) {
  if (JS_IsNull(value) || JS_IsUndefined(value)) return nullptr;
  return fromJS<T>(ctx, value, es);
}

// Applies the queued re-homing moves (binding call return, before callback
// invocation, microtask checkpoint; ARCHITECTURE.md §6.3).
void applyPendingRehoming(Runtime& runtime);
// Queues a moved subtree (the ScriptHooks::wrapperOwnerChanged entry).
void queueRehoming(ScriptWrappable& subtreeRoot);

// True for class ids registered through Runtime::classIdFor (wrapper classes).
bool isWrapperClassId(JSClassID id);

// JSClassDef callbacks shared by every wrapper class (Runtime::classIdFor).
void wrapperFinalizer(JSRuntime* rt, JSValueConst value);
void wrapperGCMark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc);

}  // namespace web::js
