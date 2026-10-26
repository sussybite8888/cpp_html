// Internal bookkeeping of js::Runtime and js::Realm (docs/design/js.md §2-§5,
// ARCHITECTURE.md §6.3-§6.9). Included only by src/js .cpp files: the public
// headers keep the State structs opaque.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "base/atomic_string.h"
#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "js/quickjs_interop.h"

namespace web::js {

class ModuleMap;

// One entry of the active (pending-activity) list, ARCHITECTURE.md §6.5.
struct ActiveEntry {
  JSValue wrapper;  // uncounted: the wrapper's finalizer removes the entry
  Realm* realm;
  bool held;        // a counted, unreported root is held while true
};

// JSAtom -> AtomicString cache for the exotic-method layer (js.md §5): no
// JS_AtomToCStringLen per property access. Keys are dup'ed atoms, so an atom
// id is never reused for another string while it is cached.
struct AtomEntry {
  AtomicString name;
  bool isString = false;     // false for symbols
  bool isArrayIndex = false;  // WebIDL "array index" (ToString(ToUint32(P)) == P, < 2^32 - 1)
  uint32_t index = 0;
};

struct Runtime::State {
  EventLoop* loop = nullptr;
  JSRuntime* rt = nullptr;
  JSContext* utility = nullptr;
  std::vector<JSContext*> contexts;  // the original reference of every realm context
  std::vector<Realm*> realms;
  std::unordered_map<const void*, Realm*> globals;
  JSValueSlot* liveHead = nullptr;
  size_t liveCount = 0;
  size_t wrapperCount = 0;
  bool shutdown = false;
  bool interruptAll = false;
  bool interrupted = false;
  int gcDepth = 0;         // inside Runtime::runGC / shutdown's JS_RunGC
  int finalizerDepth = 0;  // inside a wrapper finalizer (QuickJS's own GC included)
  double timeLimit = 0;
  double scriptStart = 0;
  double wallOffsetSeconds = 0;  // wall clock (s) - monotonic clock (s) at construction
  double lastRealmCreation = 0;
  bool deterministic = false;
  uint64_t nextRealmSerial = 1;
  // C++ microtasks waiting as QuickJS jobs (ARCHITECTURE.md §8.3).
  std::unordered_map<int64_t, Task> cppMicrotasks;
  int64_t nextMicrotask = 1;
  bool inCheckpoint = false;
  double checkpointStart = 0;

  // Wrappers (js.md §4).
  std::vector<ActiveEntry> active;
  std::vector<std::pair<RefPtr<RefCountedBase>, ScriptWrappable*>> pendingRehoming;
  bool applyingRehoming = false;
  bool gcThresholdSaved = false;
  size_t savedGCThreshold = 0;
  std::vector<JSValue> temporaryRoots;              // ensureWrapper(), released at depth-0 checkpoints
  std::unordered_set<WrapperRefBase*> heldWrapperRefs;  // every WrapperRef holding a wrapper count
  std::unordered_map<JSAtom, AtomEntry> atoms;
  // Positive prototype-chain lookups of legacy platform objects, keyed by
  // (prototype object, atom) (js.md §5 "prototype-first lookup"). The atoms
  // are dup'ed; cleared when a realm (and so its prototypes) goes away.
  struct ProtoKeyHash {
    size_t operator()(const std::pair<const void*, JSAtom>& k) const {
      return std::hash<const void*>()(k.first) ^ (static_cast<size_t>(k.second) * 0x9e3779b97f4a7c15ull);
    }
  };
  std::unordered_set<std::pair<const void*, JSAtom>, ProtoKeyHash> protoHas;
  // The interface prototype objects of every live realm (each held by its
  // realm, so an address is never reused while it is listed): only lookups
  // starting at one of them are cached, never ones starting at a script
  // object whose memory could be reused after it is collected.
  std::unordered_set<const void*> interfacePrototypes;
  // Private symbol keying a bridged JS promise's holder (promise_bridge.cpp).
  JSAtom promiseHolderAtom = 0;
  // Private symbol marking every realm's global object, so a destroyed
  // realm's global (no longer in `globals`) is still recognised.
  JSAtom globalMarkerAtom = 0;
  // The well-known symbols (ECMA-262 §6.1.5.1, shared by every realm of the
  // runtime), read from the first realm before any script ran (dup'ed).
  std::unordered_map<std::string, JSAtom> wellKnownSymbols;
  // Class ids of built-in classes, read from live instances (structured clone).
  JSClassID plainObjectClass = 0, booleanClass = 0, numberClass = 0, stringClass = 0, bigIntClass = 0,
            symbolClass = 0;
};

// Intrinsics captured when the realm is created, before any script runs, so
// that structured clone and the exotic layers never call user-replaced
// globals (HTML §2.7 uses the abstract operations, not the properties).
enum class Intrinsic : uint8_t {
  MapCtor, MapForEach, MapSet, SetCtor, SetForEach, SetAdd, ObjectCtor, DateGetTime, RegExpCtor, RegExpSourceGetter, RegExpFlagsGetter, BigIntCtor,
  BooleanValueOf, NumberValueOf, StringValueOf, BigIntValueOf, ArrayBufferCtor, ArrayBufferResizable,
  ArrayBufferMaxByteLength, DataViewCtor, DataViewBufferGetter, DataViewByteOffsetGetter, DataViewByteLengthGetter,
  ReflectSet, ObjectPrototype, ArrayValues, IteratorPrototype,
  AsyncIteratorPrototype, Error, EvalError, RangeError, ReferenceError, SyntaxError, TypeError, URIError, Count
};

struct Realm::State {
  Runtime* runtime = nullptr;
  GlobalKind kind = GlobalKind::Window;
  ScriptWrappable* globalObject = nullptr;
  const WrapperTypeInfo* globalType = nullptr;
  dom::ExecutionContext* context = nullptr;
  dom::Document* document = nullptr;
  uint64_t serial = 0;
  JSContext* ctx = nullptr;             // JS_DupContext reference held for the realm's lifetime
  JSValue global = JS_UNDEFINED;        // counted
  JSValue originalDate = JS_UNDEFINED;  // the intrinsic Date the virtual-clock wrapper forwards to
  JSValue windowProperties = JS_UNDEFINED;  // counted (Window realms)
  JSValue intrinsics[static_cast<size_t>(Intrinsic::Count)] = {};
  std::unordered_map<const WrapperTypeInfo*, JSValue> prototypes;          // counted
  std::unordered_map<const void*, JSValue> internalPrototypes;              // iterator prototypes etc., counted
  // Cross-origin objects of this realm's Window / Location, per accessing
  // realm (serial-checked): counted roots, released with the realm's roots.
  std::unordered_map<const Realm*, std::pair<uint64_t, JSValue>> crossOriginProxies;
  std::unordered_map<const Realm*, std::pair<uint64_t, JSValue>> crossOriginLocations;
  std::vector<JSValue> roots;  // realm roots: counted, never reported
  std::unique_ptr<ModuleMap> moduleMap;
  uint64_t randomState[2] = {0, 0};  // xorshift128+ (deterministic Math.random)
  bool detached = false;

  JSValueConst intrinsic(Intrinsic i) const { return intrinsics[static_cast<size_t>(i)]; }
};

// The realm a wrapper was created in, or null when that realm is gone
// (its WrapperData keeps the pointer plus the realm's serial).
Realm* liveRealm(Realm* realm, uint64_t serial);
// True for the global object of any realm of the runtime of `ctx`, alive
// or destroyed (realm.cpp; cross-origin filtering never hands one out raw).
bool isRealmGlobalObject(JSContext* ctx, JSValueConst value);
// Realm lookups used by toJS and the bindings (realm.cpp).
Realm* realmForExecutionContextInternal(const dom::ExecutionContext* context);

// Wrapper creation without the toJS shortcuts (wrapper.cpp): `prototype`
// JS_UNDEFINED means the interface (or custom element) prototype.
JSValue createWrapperObject(Realm& realm, ScriptWrappable& object, const WrapperTypeInfo& type,
                            JSValueConst prototype);

// Process-wide class ids (runtime.cpp): every runtime registers the same id
// for the same key, so wrapperDataOf() needs no runtime.
JSClassID processClassId(const void* key, bool isWrapper);
// Registers `def` under `key` in `rt` on first use; returns the id.
JSClassID internalClassId(JSRuntime* rt, const void* key, const JSClassDef& def);

// The AtomEntry of `atom` (cached per runtime; a copy, so a cache flush in
// a nested lookup never invalidates it).
AtomEntry atomEntry(JSContext* ctx, JSAtom atom);
// True when `proto` or its prototype chain has `atom` (JS_HasProperty),
// with positive answers cached per (prototype, atom). -1 on exception.
int prototypeChainHas(JSContext* ctx, JSValueConst proto, JSAtom atom);
// Drops the cache above (a realm's prototypes are going away).
void clearPrototypeCache(Runtime& runtime);

// The [[ViewedArrayBuffer]] (new reference), [[ByteOffset]] and
// [[ByteLength]] of the DataView `view`, read through the original
// %DataView.prototype% getters of the realm of `ctx`, never through
// script-replaceable properties (binding_support.cpp). False with an
// exception pending (a detached or out-of-bounds view, not a DataView).
bool dataViewSlots(JSContext* ctx, JSValueConst view, JSValue* buffer, double* offset, double* length);

}  // namespace web::js
