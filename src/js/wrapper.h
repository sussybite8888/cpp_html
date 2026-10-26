// Wrappers: WrapperTypeInfo, WrapperData, toJS/fromJS, ensureWrapper
// (docs/design/js.md §4, ARCHITECTURE.md §6.2-§6.5). Internal header.
//
// - Type dispatch: toJS reads object->wrapperTypeKey()->info (following
//   `fallback` keys of DEFINE_WRAPPERTYPEINFO_AS classes); for elements in the
//   "custom" state it uses the custom element definition's prototype
//   (js/custom_element.h). fromJS<T> checks the WrapperTypeInfo parent chain
//   and converts with type->toNative.
// - Realm: wrappers of nodes are created in Realm::forDocument(node.document())
//   when that realm exists, everything else in the realm passed to toJS (the
//   relevant realm of `this` for operation results, the current realm for
//   constructors), ARCHITECTURE.md §6.2.
// - Owner sets: creating a wrapper for an object whose wrapperOwner() is set
//   first ensures the owner's wrapper, appends a counted reference to the new
//   wrapper to the owner's WrapperData::ownedWrappers and stores a counted
//   reference to the owner's wrapper in WrapperData::ownerWrapper.
// - gc_mark marks exactly: ownerWrapper, every ownedWrappers entry, every
//   sameObjectSlots entry, and every JSValueSlot / WrapperRef reported by
//   object->traceJS(markingTracer). Each is a counted reference; nothing else.
// - Finalizer: (1) object->traceJS(releasingTracer); (2) free ownedWrappers and
//   sameObjectSlots; (3) free ownerWrapper (the owner's WrapperData is reached
//   only through it, a null opaque meaning the owner was finalized first);
//   (4) object->setWrapperObject(nullptr); (5) ref->deref(). Finalizers never
//   call toJS, ensureWrapper, dispatch events or run microtasks.
// - Re-homing (notifyWrapperOwnerChanged) only queues the moved subtree root;
//   applyPendingRehoming() runs at safe points (BindingCallScope exit,
//   CallbackBase::invoke, the microtask checkpoint, Runtime::runGC). While
//   moves are pending QuickJS's automatic GC is suspended, so no collection
//   ever sees a half-moved tree.
// - Active list: wrappers of classes whose mayHavePendingActivity() is true
//   are held from creation until the first poll (end of the task's
//   checkpoint), then held exactly while hasPendingActivity() is true.
#pragma once

#include <cstdint>
#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "js/quickjs_interop.h"

namespace web {
class ThreadSafeRefCountedBase;
}

namespace web::js {

class SerializedReader;
class SerializedWriter;
class TransferWriter;

struct SerializableOps {  // [Serializable] / [Transferable] (js.md §8, HTML §2.7)
  bool (*serialize)(ScriptWrappable&, SerializedWriter&, ExceptionState&);
  RefPtr<RefCountedBase> (*deserialize)(Realm&, SerializedReader&, ExceptionState&);
  bool (*transfer)(ScriptWrappable&, TransferWriter&, ExceptionState&);  // null when not transferable
  // Addition: the transfer-receiving steps (HTML §2.7.6 step 3.1): a new
  // object from the state `transfer` recorded. Null when not transferable.
  RefPtr<RefCountedBase> (*receiveTransfer)(Realm&, ThreadSafeRefCountedBase* state, ExceptionState&);
};

enum ExposureBits : uint32_t { kExposedWindow = 1, kExposedDedicatedWorker = 2 };

struct WrapperTypeInfo {
  const char* interfaceName;
  const WrapperTypeInfo* parent;
  void (*installPrototype)(Realm&, JSValue prototype);    // generated: attributes, operations, constants
  void (*installInterface)(Realm&, JSValue global);       // generated: constructor, statics, constants
  // [LegacyUnforgeable] own properties of this interface only (js walks the
  // parent chain, base first, on wrapper creation). For isGlobal types it
  // receives the realm's global at realm creation and also defines the
  // regular attributes and operations, which WebIDL §3.7.6 [Global] puts on
  // the global object itself.
  void (*installUnforgeable)(Realm&, JSValue instance);
  // Generated cast for fromJS; `opaque` is the wrapper's ScriptWrappable*.
  ScriptWrappable* (*toNative)(void* opaque);
  const JSClassExoticMethods* exotic;                     // named/indexed properties, legacy platform objects
  JSClassCall* call;                                      // callable wrappers (HTMLAllCollection)
  uint32_t exposureMask;                                  // ExposureBits
  // [SameObject] attribute caches, cumulative: an interface's slots follow
  // its parents' (indices assigned base first), so a derived type's count
  // includes every inherited slot.
  uint8_t sameObjectSlotCount;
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
  // --- bookkeeping (js-runtime-gc) ---
  uint64_t realmSerial;   // relevantRealm's serial: a destroyed realm is never used
  uint32_t ownedIndex;    // index in the owner's ownedWrappers (O(1) removal on re-homing)
  uint32_t activeIndex;   // index in the runtime's active list, kNotActive otherwise
  JSValue sameObjectSlots[];  // type->sameObjectSlotCount counted values (flexible member)

  static constexpr uint32_t kNotActive = 0xffffffffu;
};

// Identity-preserving; dispatches on object->wrapperTypeKey(). Null -> JS null;
// an object without a registered WrapperTypeInfo -> JS null. Returns a new
// reference (JS_EXCEPTION on allocation failure).
JSValue toJS(Realm& realm, ScriptWrappable* object);
// [HTMLConstructor] / upgrade: the wrapper with prototype `prototype` (an
// existing wrapper gets JS_SetPrototype). New reference.
JSValue toJSWithPrototype(Realm& realm, ScriptWrappable& object, JSValueConst prototype);
// Creates the wrapper when missing (in the realm of the owner chain or of the
// node's document, else the current realm) and holds it until the next
// depth-0 microtask checkpoint. No-op inside GC or after shutdown.
void ensureWrapper(ScriptWrappable& object);

// The WrapperTypeInfo the registry recorded for `object`'s key (following
// fallback keys), or null before bindings::initialize().
const WrapperTypeInfo* wrapperTypeInfoFor(const ScriptWrappable& object);
// True when `type` is `base` or inherits from it.
bool inheritsFrom(const WrapperTypeInfo* type, const WrapperTypeInfo* base);
// The WrapperData of a wrapper object, or null for any other value (and for
// a wrapper already finalized inside a collected cycle).
WrapperData* wrapperDataOf(JSValueConst value);
// The live relevant realm of a wrapper, or of a realm global (null for other
// values and destroyed realms).
Realm* relevantRealmOf(JSValueConst wrapper);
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

// Process-wide interface registry (structured clone finds [Serializable]
// types by name): the generated registry calls it for every type; every
// type that reaches Runtime::classIdFor is registered too.
void registerWrapperTypeInfo(const WrapperTypeInfo& type);
const WrapperTypeInfo* wrapperTypeInfoByName(const char* interfaceName);

// Applies the queued re-homing moves (ARCHITECTURE.md §6.3).
void applyPendingRehoming(Runtime& runtime);
// Queues a moved subtree (the ScriptHooks::wrapperOwnerChanged entry).
void queueRehoming(ScriptWrappable& subtreeRoot);
// Polls the active list (ARCHITECTURE.md §6.5): holds the wrappers whose
// object has pending activity and releases the others.
void pollActiveList(Runtime& runtime);
// Re-polls one object now; only acquires holds (releasing could finalize the
// caller's object under it), releases wait for the next poll.
void pollActiveObject(ScriptWrappable& object);
// Releases every hold of `realm` (or of every realm) and empties its entries.
void clearActiveList(Runtime& runtime, Realm* realm);
// Releases the ensureWrapper() holds.
void releaseTemporaryRoots(Runtime& runtime);

// True for class ids registered through Runtime::classIdFor (wrapper classes).
bool isWrapperClassId(JSClassID id);

// JSClassDef callbacks shared by every wrapper class (Runtime::classIdFor).
void wrapperFinalizer(JSRuntime* rt, JSValueConst value);
void wrapperGCMark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc);

// A binding call (generated C functions open one first thing): makes
// Realm::current() the realm of `ctx` for C++ code running inside the call,
// and applies pending re-homing when the call returns (a safe point, §6.3).
class BindingCallScope {
 public:
  explicit BindingCallScope(JSContext* ctx);
  ~BindingCallScope();
  BindingCallScope(const BindingCallScope&) = delete;
  BindingCallScope& operator=(const BindingCallScope&) = delete;
  static JSContext* currentContext();  // innermost binding call, or null

 private:
  JSContext* ctx_;
};

}  // namespace web::js
