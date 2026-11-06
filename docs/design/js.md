# js and bindings modules design

`web::js` (library `web_js`, depends on base, dom, html, loader, url, encoding and QuickJS-ng v0.17.0) integrates the
JavaScript engine: runtimes, realms, wrappers and GC rooting, the binding support library used by generated code,
script execution for HTML (classic and module scripts, event handler attributes, `javascript:` URLs), microtasks,
structured serialization, DOMException and the en-US `Intl` subset. `web::bindings` (library `web_bindings`, only with
`CPP_HTML_ENABLE_JS`, depends on every module) contains the code generated from WebIDL plus hand-written custom
bindings. The memory model is ARCHITECTURE.md §6; this document specifies the APIs.

QuickJS facts relied on (verified in `third_party/quickjs/quickjs.h` and `quickjs.c`): `JS_NewClassID`/`JS_NewClass`
with `JSClassDef.gc_mark`, `finalizer`, `call` and `exotic`; `JS_SetOpaque`/`JS_GetOpaque` (refused for class ids
below `JS_CLASS_INIT_COUNT`, so the context's global, a `JS_CLASS_OBJECT`, carries no opaque, quickjs.c:12094 and
58726); `JS_MarkValue`; `JS_RunGC` (trial deletion: `gc_decref_child` decrements one count per marked child,
quickjs.c:7365; `gc_free_cycles` frees every object of a collected cycle whatever its refcount, quickjs.c:7473, and
`free_object` resets class id and opaque after the finalizer, quickjs.c:7084); `JS_IsLiveObject`;
`JS_NewStringUTF16`/`JS_ToCStringLenUTF16`/`JS_FreeCStringUTF16`; `JS_NewPromiseCapability`; `JS_EnqueueJob`;
`JS_ExecutePendingJob`; `JS_SetHostPromiseRejectionTracker`; `JS_SetInterruptHandler`; `JS_SetModuleLoaderFunc2`
(synchronous, returns `JSModuleDef*`, quickjs.h:1210; dynamic `import()` calls it from a job, quickjs.c:31908) and
`JS_SetModuleNormalizeFunc2`; `JS_NewCFunctionData`; `JS_SetPropertyFunctionList` (lazily materialised through
`JS_AUTOINIT`, quickjs.c:40754); `JS_SetIsHTMLDDA`; `JS_SetMemoryLimit`; `JS_SetMaxStackSize` (default 1 MB,
`JS_DEFAULT_STACK_SIZE`, quickjs.h:442); `JS_UpdateStackTop`; `JS_NewContextRaw` + `JS_AddIntrinsic*`;
`JS_DetachArrayBuffer`; `JS_ComputeMemoryUsage`. `JS_FreeRuntime` asserts an empty object list only in debug builds,
so teardown is checked explicitly (§2). QuickJS-ng has no ECMA-402 (`Intl` absent) and no WebAssembly.

## 1. Files

```
src/js/
  runtime.h/.cpp            Runtime (one per Page or worker): JSRuntime, class registry, GC policy, interrupts,
                            global -> Realm map, live-slot list, teardown
  realm.h/.cpp              Realm (one per global): JSContext, global object setup, interface objects, module map,
                            settings object, realm roots, active list
  value.h/.cpp              ScriptValue, ValueHandle (JSValueSlot-backed; no QuickJS types in the header)
  quickjs_interop.h         the only header with QuickJS types for use outside value.cpp (src/js, src/bindings only)
  wrapper.h/.cpp            WrapperTypeInfo, WrapperData, toJS/fromJS, ensureWrapper, owned sets, re-homing, finalizers
  gc.h/.cpp                 JSTracer implementations (marking, releasing), active (pending-activity) list, ScriptHooks
  binding_support.h/.cpp    conversion and helper API for generated code (section 5)
  exceptions.h/.cpp         ExceptionState -> JS throw, DOMException interface implementation
  promise_bridge.h/.cpp     web::Promise <-> JS promise, ScriptPromiseResolver
  callback.h/.cpp           CallbackBase for JS-backed callback functions/interfaces; JSEventListener, JSEventHandler
  cross_origin.h/.cpp       CrossOriginWindowProxy, CrossOriginLocation exotic classes (body: browser-navigation's request)
  structured_clone.h/.cpp   StructuredSerializer / StructuredDeserializer (HTML §2.7)
  bootstrap/*.cpp           wave-0 bootstrap globals (console, timers, window/self aliases) installed only for names
                            the generated registry has not defined
  intl/*.h/.cpp             en-US ECMA-402 subset (js-intl package)
  script/script_host.h/.cpp ScriptHostImpl (dom::ScriptHost) classic + module scripts, handlers, javascript: URLs
  script/module_map.h/.cpp  module graph fetching (loader), import maps, dynamic import, import.meta
  no_js.cpp                 CPP_HTML_ENABLE_JS=OFF variant (ScriptHost with scripting disabled, no-op hooks)
  manifests/js_core.json    DOMException, structuredClone (js-runtime-gc)
  manifests/js_script.json  queueMicrotask, reportError (js-script-execution)
src/bindings/
  bindings.h/.cpp           initialize(): installs the generated registry into js::Runtime
  support/*.h               templates shared by generated files (if any beyond js/binding_support.h)
  custom/<module>/*.cpp     hand-written bindings for members marked "custom" in manifests (owners: WORKPLAN §1.3)
tools/gen/gen_bindings.py, tools/gen/webidl/*.py      generator and WebIDL parser
tests/bindings/<area>/*.js                             JS-level tests (html_render --script-test)
```

**Header split for the JS-off build.** `runtime.h`, `realm.h`, `value.h`, `structured_clone.h`, `promise_bridge.h`
and `script/script_host.h` are the public headers that webapi and browser include; they contain no QuickJS types
(only `struct JSContext; struct JSRuntime;` forward declarations) and `no_js.cpp` implements them. Everything that
takes or returns `JSValue` is in `quickjs_interop.h`, included only by src/js and src/bindings. w0-js-bindings'
acceptance compiles `web_webapi` and `web_browser` with `-DCPP_HTML_ENABLE_JS=OFF`.

## 2. Runtime and Realm

```cpp
class Runtime {
 public:
  explicit Runtime(EventLoop&);   // constructed on the engine thread (64 MB stack): JS_NewRuntime, JS_UpdateStackTop,
                                  // JS_SetMaxStackSize(rt, 32 MB), installs the base ScriptHooks and the microtask
                                  // enqueuer (ARCHITECTURE.md §8.3)
  ~Runtime();                     // calls shutdown() if not done
  void shutdown();                // ARCHITECTURE.md §6.9 step 4; afterwards every hook and slot destructor is a no-op
  JSClassID classIdFor(const WrapperTypeInfo&);   // registers the class on first use
  void runGC();                                   // JS_RunGC after an active-list poll
  bool inGC() const;                              // true inside JS_RunGC (hooks are no-ops)
  void setExecutionTimeLimit(double seconds);     // interrupt handler; 0 = none
  void setMemoryLimit(size_t bytes);
  Realm* realmForGlobal(const void* globalObject) const;   // the global -> Realm map
  size_t liveWrapperCount() const;                // WrapperData counter (teardown check)
  static Runtime* current();                      // runtime of the running script (main thread: the page's)
};
class Realm {
 public:
  enum class GlobalKind : uint8_t { Window, DedicatedWorker };
  Realm(Runtime&, GlobalKind, ScriptWrappable& globalObject, const WrapperTypeInfo& globalType,
        dom::ExecutionContext&);
  ~Realm();                                        // only with its Window / WorkerGlobalScope
  Runtime& runtime() const; dom::ExecutionContext& executionContext() const;
  // HTML environment settings object
  dom::Document* document() const; const url::URL& baseURL() const; const std::string& origin() const;
  // realm roots: counted, deliberately unreported (ARCHITECTURE.md §6.3)
  void addRoot(ScriptWrappable&);                  // document, location, history, navigator, ...
  void releaseRoots();                             // ScriptHost::documentDetached
  ModuleMap& moduleMap();
  static Realm* current();                         // as built: the realm on top of the host execution-context stack,
                                                   // not the running C function's ctx; null inside microtasks
  static Realm* entry(); static Realm* incumbent();   // section 7, execution-context stack
  static Realm* forDocument(dom::Document&);
  static Realm* relevantFor(const ScriptValue& object);   // realm recorded in the object's WrapperData
};
using InterfaceInstaller = void (*)(Realm&);      // generated registry: defines every exposed interface on the global
void setInterfaceInstaller(InterfaceInstaller);   // called by web::bindings::initialize()
// quickjs_interop.h: JSContext* context(Realm&); JSValueConst global(Realm&); JSValue prototypeFor(Realm&, const WrapperTypeInfo&);
```

**Realm creation.**
1. `JS_NewContextRaw` plus an explicit intrinsic list: BaseObjects, Date, Eval, RegExpCompiler, RegExp, JSON, Proxy,
   MapSet, TypedArrays, Promise, BigInt, WeakRef, plus `AToB` only if it passes the forgiving-base64 tests (else
   `atob`/`btoa` come from the generated WindowOrWorkerGlobalScope binding). **Not** `JS_AddPerformance` (its
   `performance` global reads the real clock) and **not** QuickJS's DOMException intrinsic (our `exceptions.cpp`
   DOMException is the one interface implementation).
2. The global stays the context's plain object. Its prototype chain is set with `JS_SetPrototype`: global ->
   WindowProperties (an exotic-class object resolving named frames and `id`/`name` elements) -> `Window.prototype` ->
   `EventTarget.prototype` -> `Object.prototype`. `[Global]` members and the `[LegacyUnforgeable]` `window`,
   `document`, `location`, `top` are defined as own properties. Worker globals use `DedicatedWorkerGlobalScope`.
3. Every exposed interface object is installed **eagerly** by the registry installer (function lists are
   materialised lazily by `JS_AUTOINIT`, so the cost is small; w0-js-bindings measures it per realm and records it in
   docs/STATUS.md).
4. The Runtime records global -> Realm; the Realm holds `JS_DupContext` and a counted global reference for its whole
   lifetime. Generated `this` conversion for Window and EventTarget consults the map first and treats undefined `this`
   as the current realm's global (WebIDL `[Global]`). After the Realm is destroyed the map entry is gone and calls on a
   stale global throw TypeError.
5. `Date`: after creation, `globalThis.Date` is replaced by a wrapper constructor whose `Date.now()` and argument-less
   `new Date()` read the EventLoop's virtual wall clock when virtual time is on (it forwards `new.target` through
   `JS_CallConstructor2` and fixes `Date.prototype.constructor`); `Math.random` is reseeded deterministically under
   `--deterministic`. The `SharedArrayBuffer` global is deleted in Window realms (not cross-origin isolated).

**Teardown** (ARCHITECTURE.md §6.9): `Runtime::shutdown()` releases realm roots, active lists and owned sets, walks
the intrusive list of every live JSValueSlot/ScriptValue, frees and empties each, marks the runtime dead (generation
check, so later destructors are no-ops), `JS_FreeContext`s every realm, runs `JS_RunGC`, asserts (in Release too)
`liveWrapperCount() == 0` and `JS_ComputeMemoryUsage().obj_count == 0`, then `JS_FreeRuntime`. js-runtime-gc's tests
run this check after every test.

## 3. Values

```cpp
class ScriptValue {            // owning, copyable handle; storage is a web::JSValueSlot (no QuickJS types here)
 public:
  ScriptValue(); static ScriptValue undefined(); static ScriptValue null();
  bool isUndefined() const; bool isNull() const; bool isObject() const; bool isFunction() const; ...
  const JSValueSlot& slot() const;
};
class ValueHandle {            // member storage inside C++ objects; MUST be reported by the owner's traceJS
 public:
  void set(ScriptWrappable& owner, const ScriptValue&);   // dups; calls ensureWrapper(owner) (ARCHITECTURE.md §6.4)
  void clear(); bool isEmpty() const; ScriptValue get() const;
  void trace(JSTracer& t) const { t.trace(slot_); }
 private: JSValueSlot slot_;
};
// quickjs_interop.h: ScriptValue adopt(JSContext*, JSValue); JSValueConst raw(const ScriptValue&);
//                    void setHandle(ValueHandle&, ScriptWrappable&, JSContext*, JSValueConst);  // a free function (as built)
```

Every JSValueSlot created while JS is on is linked into the Runtime's intrusive live list (for teardown). Copying a
slot dups, destroying frees, both through the ScriptHooks; after `shutdown()` both are no-ops.

## 4. Wrappers

```cpp
struct SerializableOps {   // [Serializable] / [Transferable] (section 8)
  bool (*serialize)(ScriptWrappable&, SerializedWriter&, ExceptionState&);
  RefPtr<RefCountedBase> (*deserialize)(Realm&, SerializedReader&, ExceptionState&);
  bool (*transfer)(ScriptWrappable&, TransferWriter&, ExceptionState&);   // null when not transferable
};
enum ExposureBits : uint32_t { kExposedWindow = 1, kExposedDedicatedWorker = 2 };
struct WrapperTypeInfo {
  const char* interfaceName; const WrapperTypeInfo* parent;
  void (*installPrototype)(Realm&, JSValue prototype);           // generated: attributes, operations, constants
  void (*installInterface)(Realm&, JSValue global);              // generated: constructor, statics, constants
  void (*installUnforgeable)(Realm&, JSValue instance);          // [LegacyUnforgeable] own properties (Event.isTrusted,
                                                                 // document.location, window.top...), on wrapper creation
  ScriptWrappable* (*toNative)(void* opaque);                    // generated static_cast for fromJS
  const JSClassExoticMethods* exotic;                            // named/indexed properties, legacy platform objects
  JSClassCall* call;                                             // callable wrappers (HTMLAllCollection)
  uint32_t exposureMask;                                         // ExposureBits
  uint8_t sameObjectSlotCount;                                   // [SameObject] attribute caches
  const SerializableOps* serializable;
  bool isNode;                    // owner is the shadow-including root; participates in re-homing
  bool isGlobal;                  // Window / WorkerGlobalScope interfaces (this-conversion uses the global map)
  bool isLegacyPlatformObject;    // has exotic methods (named/indexed getters)
  bool isActive;                  // class sets mayHavePendingActivity(): register wrappers in the active list
};
struct WrapperData {
  ScriptWrappable* object; RefCountedBase* ref;      // one strong reference, released by the finalizer
  const WrapperTypeInfo* type; Realm* relevantRealm;
  JSValue ownerWrapper;                              // counted; JS_UNDEFINED when self-owned
  std::vector<JSValue> ownedWrappers;                // counted references to the wrappers this object owns
  JSValue sameObjectSlots[];                         // type->sameObjectSlotCount counted values (flexible member)
};
JSValue toJS(Realm&, ScriptWrappable* object);       // identity-preserving; dispatches on object->wrapperTypeKey()
template <class T> T* fromJS(JSContext*, JSValueConst, ExceptionState&);     // TypeError on mismatch
template <class T> T* fromJSNullable(JSContext*, JSValueConst, ExceptionState&);
void ensureWrapper(ScriptWrappable&);
```

- **Type dispatch.** `toJS` takes no static type: it reads `object->wrapperTypeKey()->info` (following `fallback`
  keys for `DEFINE_WRAPPERTYPEINFO_AS` classes). For elements, it first asks `dom::Element::customElementDefinition()`
  for the definition's prototype; upgrading an element that already has a wrapper calls `JS_SetPrototype`.
  `fromJS<T>` checks the WrapperTypeInfo parent chain and converts with `type->toNative`.
- **gc_mark** marks exactly: `ownerWrapper`, every `ownedWrappers` entry, every `sameObjectSlots` entry, and every
  JSValueSlot and WrapperRef reported by `object->traceJS(markingTracer)`. Each is a counted reference; nothing else
  is ever marked. There is no `traceWrapper`.
- **Finalizer**: (1) `object->traceJS(releasingTracer)` frees and empties every reported slot and WrapperRef (legal
  during `JS_GC_PHASE_REMOVE_CYCLES`); (2) free `ownedWrappers` and `sameObjectSlots`; (3) free `ownerWrapper` (the
  owner's WrapperData is reached only through it; a null opaque means the owner was finalized first, so nothing else
  is touched); (4) `object->setWrapperObject(nullptr)`; (5) `ref->deref()`. Finalizers never call toJS, ensureWrapper,
  dispatch events or run microtasks.
- **Re-homing** (`notifyWrapperOwnerChanged`) only queues the moved subtree root; js applies pending moves at safe
  points (binding call return, before callback invocation, microtask checkpoint), ARCHITECTURE.md §6.3.
- **Active list** (ARCHITECTURE.md §6.5): wrappers of classes with `isActive` are added at creation; after every task
  and before every GC js polls `hasPendingActivity()` and holds or releases an unreported counted root. Classes that
  set the flag: XMLHttpRequest, FileReader, WebSocket, EventSource, MessagePort, BroadcastChannel, Worker,
  IntersectionObserver, ResizeObserver, MutationObserver, PerformanceObserver, FontFace, FontFaceSet, Animation
  (CSSAnimation, CSSTransition), HTMLImageElement, HTMLMediaElement, IDBRequest, IDBTransaction, IDBDatabase,
  AbortSignal, ReadableStream readers fed by native sources, ViewTransition.
- **Cross-origin objects** (`cross_origin.h`): `CrossOriginWindowProxy` and `CrossOriginLocation` are exotic classes
  whose get/set/defineProperty/getOwnPropertyNames allow only the HTML §7.2.3 cross-origin properties (others throw
  SecurityError). They are created per (accessing realm, target Window), cached on the target Frame, and returned by
  `contentWindow`, `window.parent/top/frames[i]` and `location` across origins; same-origin access returns the target
  global directly. js declares and implements the classes; browser-navigation decides when to use them.

## 5. Binding support (`binding_support.h`) used by generated code

- IDL conversions (WebIDL §3.2): `bool toBoolean(...)`; `int32_t toLong(ctx, v, IntegerConversion /* Normal |
  EnforceRange | Clamp */, ExceptionState&)` and the other integer widths; `double toDouble(ctx, v, bool restricted,
  ExceptionState&)`; `float toFloat`; `String toDOMString(ctx, v, ExceptionState&, NullHandling)`;
  `String toUSVString(...)`; `std::string toByteString(...)`; `AtomicString toAtomicString(...)`;
  `std::optional<T>` for nullable; `std::vector<T> toSequence<T>(...)` (iterable protocol);
  `std::vector<std::pair<String, T>> toRecord<T>(...)`; `ScriptValue` for `any`/`object`; enum conversion via generated
  tables (TypeError on unknown value for arguments, ignore for attribute setters); dictionaries via generated
  `fromJS(ctx, v, CppStruct&, ExceptionState&)` (rules in §6); unions via generated `std::variant` converters following
  the WebIDL union resolution order.
- **Buffer sources.** By default `BufferSource` / `ArrayBuffer` / `ArrayBufferView` arguments are copied into `Bytes`
  (`ByteSpan` for read-only use). The manifest flag `"bufferMode": "inPlace" | "copy" | "transfer"` changes that:
  `inPlace` passes `js::ArrayBufferViewRef` (the JS view object, its element type, and a mutable `std::span<uint8_t>`
  valid for the duration of the call), used by `crypto.getRandomValues` (fills the caller's array and returns the
  same object, so uuid/nanoid work), `TextEncoder.encodeInto`, `ReadableStreamBYOBReader.read`; `transfer` detaches
  with `JS_DetachArrayBuffer` (structuredClone transfer, BYOB). `[AllowShared]` is accepted.
- Return conversions: `toJS(realm, String)` (null String -> null for nullable, else ""), numbers (`-0` preserved),
  sequences -> arrays, `RefPtr<Promise>` -> its JS promise (`promise_bridge.h`; the same `web::Promise` always gives
  the same JS object), wrappables via `toJS` in the relevant realm of `this` (ARCHITECTURE.md §6.2), frozen arrays for
  `FrozenArray<T>`, `[SameObject]` attributes cache the wrapper in a `WrapperData::sameObjectSlots` entry.
- Exceptions: `bool throwIfException(JSContext*, ExceptionState&)` turns a recorded exception into a JS throw
  (`DOMException` instance with name/message/code, or TypeError/RangeError/SyntaxError/ReferenceError/EvalError/
  URIError, SecurityError as DOMException). `ExceptionState::Kind::JSException` means the pending exception is
  already inside the QuickJS context: bindings return `JS_EXCEPTION` without creating a new one. Callback invokers set
  JSException when the callback throws, and C++ callers (TreeWalker/NodeIterator filters, custom element constructors
  and reactions, iterable conversions, `ToString` on objects with a throwing `toString`, dictionary getters) stop and
  propagate it. **Promise-returning operations never throw**: an ExceptionState set during the call becomes a rejected
  promise (WebIDL §3.6.9).
- `[CEReactions]`: generated code wraps the call in `dom::CEReactionsScope`.
- `[HTMLConstructor]` (HTML §3.2.3): the generated `HTMLElement` (and every HTML interface) constructor looks up
  `new.target` in the current realm's CustomElementRegistry by constructor; if absent throws TypeError; if the
  definition's construction stack is empty, creates the element (autonomous: `HTMLElement` with the definition's
  local name; customized built-in: the base interface's element with `is`); else takes the top entry, throws
  `TypeError` if it is the "already constructed" marker, replaces it with the marker and returns that element's
  wrapper with its prototype set to `new.target.prototype`. Upgrade (dom-core-shadow-custom's algorithm) pushes the
  element on the construction stack, `JS_SetPrototype`s an existing wrapper and calls the definition's constructor
  through a js hook. Implemented by js-runtime-gc (runtime pieces) and bindings-generator (generated constructors) in
  wave 2.
- Operations: overload resolution by argument count then distinguishing types (WebIDL §3.6.8); optional arguments
  with defaults; variadic arguments as `std::vector`. Extended attributes the generator must support (and its test
  IDL covers): `[LegacyLenientThis]`, `[LegacyUnforgeable]` (own properties on instances via `installUnforgeable`),
  `[Replaceable]`, `[PutForwards]`, `[LegacyLenientSetter]`, `[LegacyNullToEmptyString]`,
  `[LegacyUnenumerableNamedProperties]`, `[LegacyOverrideBuiltIns]`, `[LegacyWindowAlias]`, `[LegacyFactoryFunction]`
  (`Image`, `Option`, `Audio`; generated only, by bindings-generator), `[LegacyTreatNonObjectAsNull]`, `[NewObject]`,
  `[SameObject]`, `[Exposed]`, `[SecureContext]` (file: and http://localhost count as secure),
  `[CrossOriginIsolated]` (false), `[HTMLConstructor]`, `[Global]`, `[LegacyNoInterfaceObject]`,
  `[LegacyNamespace]`, `[Unscopable]` (a `Symbol.unscopables` object on the prototype: Element `append`, `prepend`,
  `before`, `after`, `replaceWith`, `remove`, ...; required for the `with`-based event handler scope chain),
  `[Default] object toJSON()` (generated from the attributes of the interface and its inherited interfaces that also
  have `[Default] toJSON`: DOMRect, DOMPoint, DOMQuad, DOMMatrix, every PerformanceEntry,
  `JSON.stringify(el.getBoundingClientRect())`), `[Reflect]`-style reflection hooks for html (`"reflect"` manifest
  entries), static attributes and operations, constants on both interface object and prototype.
- **Iterables, maplike, setlike** — the C++ contract the generator binds:
  - value iterable `iterable<V>`: `unsigned length() const; T item(unsigned) const` (or `std::optional<T>`), re-read on
    every `next()` (index-based, observes mutation like Blink);
  - pair iterable `iterable<K, V>`: `size_t pairCount() const; std::pair<K, V> pairAt(size_t) const`, re-read on every
    `next()` (live: Headers' sorted-and-combined list, FormData, URLSearchParams);
  - setlike: `std::vector<T> setlikeEntries() const; bool setlikeHas(const T&) const; void setlikeAdd(T); bool
    setlikeDelete(const T&); void setlikeClear();` (read-only setlike omits the mutators), the C++ object owning
    insertion order (CustomStateSet, FontFaceSet, Highlight);
  - maplike: the same with `(K, V)`: `maplikeEntries`, `maplikeGet`, `maplikeHas`, `maplikeSet`, `maplikeDelete`,
    `maplikeClear` (HighlightRegistry, StylePropertyMap-like objects);
  - async iterable: `RefPtr<AsyncIteratorSource> createAsyncIterator(args...)` with `class AsyncIteratorSource {
    virtual RefPtr<Promise> next() = 0; virtual RefPtr<Promise> returnSteps(JSValueSlot value) = 0; }`
    (ReadableStream);
  - `stringifier`.
- **Legacy platform objects**: named and indexed getters/setters/deleters via exotic methods that call the C++
  `item(index)`, `namedItem(name)`, `supportedPropertyNames()`, `setNamedItem`, `deleteNamedItem` (HTMLCollection,
  NodeList, NamedNodeMap, DOMStringMap, DOMTokenList, Storage, HTMLFormElement, HTMLSelectElement,
  HTMLOptionsCollection, CSSStyleDeclaration indices, Window named properties via the WindowProperties object,
  document named properties); `HTMLAllCollection` uses `JS_SetIsHTMLDDA` and `WrapperTypeInfo::call`. QuickJS calls
  `get_own_property` on every property access after the shape lookup, so the exotic layer must be cheap: a
  per-runtime `JSAtom -> AtomicString` cache (no `JS_AtomToCStringLen` per access), a numeric-index fast path
  (tagged-int atoms), per-document `AtomicString` name maps invalidated by the DOM tree version, and, for interfaces
  without `[LegacyOverrideBuiltIns]`, a prototype-chain check (`JS_HasProperty` on the prototype, cached per atom)
  before any C++ named lookup, so `document.getElementById` and `collection.length` never reach C++ named lookup.
- Callbacks: generated `class JS<CallbackName> final : public <CppCallbackClass>` holding a `ValueHandle`, the callback
  context realm and an `isCallbackInterface` flag; invocation pushes the execution-context stack (§7), converts
  arguments, calls the function or `handleEvent`/method, converts the result, reports uncaught exceptions to the
  realm's global `error` event (`reportException`), and pops the stack (microtask checkpoint when it empties).
  `JSEventListener` (dom::EventListener) and `JSEventHandler` (attribute handlers: `return false` cancels, `onerror`
  5-argument form, `onbeforeunload` return value) are hand-written in `callback.cpp`.

## 6. Bindings generator contract (`tools/gen/gen_bindings.py`)

Inputs: every `third_party/webref/idl/*.idl` (parsed with a full WebIDL parser in `tools/gen/webidl/`: interfaces,
partials, mixins and `includes`, namespaces, callbacks, callback interfaces, dictionaries with inheritance and
defaults, enums, typedefs, iterable/async iterable/maplike/setlike, stringifiers, specials, constructors, statics,
overloads, extended attributes) and every `src/*/manifests/*.json`.

Manifest format (one JSON object per file; a package owns its files):

```jsonc
{
  "interfaces": {
    "Node": {                                   // the IDL interface this manifest owns (exactly one owner)
      "idl": ["dom.idl"],                       // IDL fragments whose members are bound by default
      "header": "dom/node.h", "class": "web::dom::Node",
      "members": {                              // overrides; omitted members use the conventions below
        "textContent": {"get": "textContent", "set": "setTextContent"},
        "getRootNode": {"impl": "getRootNode"},
        "isConnected": {"throws": false},
        "baseURI": {"custom": true}             // implemented in src/bindings/custom/<module>/
      },
      "unimplemented": ["..."],                 // bound as throwing NotSupportedError (use sparingly)
      "custom": false                           // true: the whole interface is hand-written in custom/
    }
  },
  "partials": {                                 // members of IDL partials/mixins implemented by another module
    "Element": { "idl": ["cssom-view.idl"], "header": "layout/cssom_view.h", "freeFunctions": "web::layout",
                 "members": { "getClientRects": {"impl": "web::layout::getClientRects"} } }
  },
  "dictionaries": { "GetRootNodeOptions": { "header": "dom/node.h", "struct": "web::dom::GetRootNodeOptions" },
                    "MutationObserverInit": { "header": "dom/mutation_observer.h", "struct": "web::dom::MutationObserverInit",
                      "fields": { "attributes": {"field": "attributes", "specified": "attributesSpecified"} } } },
  "enums": { "ShadowRootMode": { "header": "dom/element.h", "enum": "web::dom::ShadowRootMode",
                                 "values": {"open": "Open", "closed": "Closed"} } },
  "callbacks": { "MutationCallback": { "header": "dom/mutation_observer.h", "class": "web::dom::MutationCallback",
                                       "method": "call" } },
  "globals": { "Window": { "header": "browser/window.h", "class": "web::browser::Window" } }
}
```

Conventions: attribute `foo` -> getter `obj.foo()` (no ExceptionState unless `"throws": true` or the IDL getter is
`[GetterThrows]`-like by manifest), setter `obj.setFoo(value, es)`; operation `bar(a, b)` -> `obj.bar(a, b, es)`;
static -> `Class::bar(ctx, a, b, es)`; constructor -> `static RefPtr<Class> Class::create(dom::ExecutionContext&,
args..., ExceptionState&)` for every interface, Window- or worker-exposed (with `"constructorContext": "realm"` the
first parameter is `js::Realm&`); `WindowOrWorkerGlobalScope` and other global mixin members are free functions taking
`dom::ExecutionContext&` first (`webapi::fetch(ExecutionContext&, RequestInfo, RequestInit, es)`); free functions in
other partials receive the object as the first parameter (`web::layout::getClientRects(Element&)`). Dictionary and enum
C++ types are hand-written by the owning module and mapped by the manifest; the generator writes only conversions.

**Dictionaries**: the default C++ field name is the IDL member name, so `"fields"` lists exceptions only. Members with
an IDL default map to plain `T` (default applied by the conversion); members without a default that are not
`required` map to `std::optional<T>`; the form `{"field": "attributes", "specified": "attributesSpecified"}` supports
existing structs that encode presence as a bool; inherited dictionaries map to C++ struct inheritance; `required`
members are checked before conversion (TypeError); members are converted in lexicographic order of their names per
WebIDL §3.2.17 (getters observable in that order).

A member present in a claimed IDL fragment but absent from the C++ class is a compile error (good: it forces a
decision); members of unclaimed fragments are not exposed and are listed in `generated/bindings/unclaimed.txt`
(reviewed by every status-wN package). An interface with no owning manifest is not exposed at all.

**Partial interface and mixin ownership.** Exactly one manifest claims each (interface, IDL file or mixin) pair. The
table (packages from WORKPLAN.md; manifest path under the package's module):

| Interface | Fragment (IDL file / mixin) | Owning package | Manifest | C++ target |
|---|---|---|---|---|
| Window | html.idl (Window, WindowEventHandlers), requestidlecallback, cssom-view (Window partial: scroll*, inner*/outer*, screen, devicePixelRatio, matchMedia), selection-api (getSelection) | w0-webapi-browser (seed), then browser-core | `src/browser/manifests/window.json` | `browser::Window` |
| Window, WorkerGlobalScope | WindowOrWorkerGlobalScope (html.idl: timers, atob/btoa, queueMicrotask, structuredClone, reportError, createImageBitmap, origin, isSecureContext, crossOriginIsolated) | browser-core (timers, atob/btoa, origin), js-script-execution (queueMicrotask, reportError: `js_script.json`), js-runtime-gc (structuredClone: `js_core.json`), canvas2d (createImageBitmap) | per package | `dom::DOMTimerManager`, free functions on `dom::ExecutionContext&` |
| Window, WorkerGlobalScope | fetch.idl (fetch), webcrypto (crypto), IndexedDB (indexedDB), performance (hr-time) | webapi-fetch-xhr, webapi-observers-perf (crypto, performance), webapi-storage-idb | per package | free functions |
| Window | html.idl WindowLocalStorage / WindowSessionStorage (localStorage, sessionStorage) | webapi-storage-idb | `src/webapi/manifests/storage.json` | free functions returning `webapi::Storage` |
| Navigator | html.idl (NavigatorID, NavigatorLanguage, NavigatorOnLine, NavigatorCookies, NavigatorPlugins, NavigatorContentUtils) | browser-core | `navigator.json` | `browser::Navigator` |
| Navigator | storage.idl (storage), web-locks (locks), clipboard-apis (clipboard), permissions, geolocation, vibration, beacon (sendBeacon), ua-client-hints (userAgentData), webdriver | webapi-storage-idb (storage), webapi-messaging-workers (locks), webapi-device-stubs (clipboard, permissions, geolocation, vibrate), webapi-fetch-xhr (sendBeacon), browser-core (userAgentData, webdriver) | per package | partial free functions |
| Document | dom.idl, html.idl (Document partial incl. cookie, title, designMode, execCommand, open/write) | bindings-dom (dom.idl), html-elements-core (html.idl core incl. cookie), html-interactive-scripting (open/write/close, designMode, execCommand routing) | `src/dom/manifests/document.json`, `src/html/manifests/html_core.json`, `html_interactive.json` | `dom::Document`, html free functions |
| Document / DocumentOrShadowRoot | cssom (styleSheets, adoptedStyleSheets), cssom-view (elementFromPoint, caretPositionFromPoint, scrollingElement), fullscreen, selection-api, web-animations (timeline, getAnimations), css-font-loading (fonts), page-visibility (hidden, visibilityState), view-transitions (startViewTransition) | bindings-cssom, paint-hit-test (elementFromPoint family) + layout-cssom-view-json (scrollingElement), webapi-device-stubs (fullscreen rejections), bindings-dom (getSelection), style-animations, style-fontfaceset, browser-core, view-transitions | per package | partial free functions |
| Element | dom.idl, DOM Parsing (innerHTML, outerHTML, insertAdjacentHTML, getHTML, setHTMLUnsafe), cssom-view (getClientRects, scroll*, client*), web-animations (animate, getAnimations), pointerevents (setPointerCapture...), css-typed-om (attributeStyleMap, computedStyleMap), ARIAMixin, fullscreen (requestFullscreen) | bindings-dom, html-serializer (`markup.json`), layout-cssom-view-json, style-animations, browser-input-focus, css-typed-om-highlight, html-elements-core (ARIAMixin), webapi-device-stubs | per package | class members or free functions |
| HTMLElement | html.idl (HTMLElement, ElementCSSInlineStyle, GlobalEventHandlers, ElementContentEditable, HTMLOrSVGElement, PopoverInvokerElement), cssom-view (offset*) | html-elements-core (most), html-interactive-scripting (popover), layout-cssom-view-json (offset*) | per package | `html::HTMLElement`, free functions |
| Range | dom.idl, cssom-view (getClientRects, getBoundingClientRect), DOM Parsing (createContextualFragment) | bindings-dom, layout-cssom-view-json, html-serializer | per package | |
| CSS namespace | cssom (escape, supports), css-properties-values-api (registerProperty), css-typed-om (number factories), css-highlight-api (highlights) | bindings-cssom (escape, supports, registerProperty), css-typed-om-highlight (factories, highlights) | per package | |

Every other interface has one owner: the package whose brief names its manifest. bindings-generator rejects a
second claim at generation time.

Outputs (in `${build}/generated/generated/bindings/`): `<module>/<Interface>.cpp` (class definition, prototype
function lists, getters/setters, operations, exotic methods, constructor, WrapperTypeInfo), `<module>/conversions.{h,cpp}`
(dictionaries, enums, unions, callbacks of that module), `wrapper_types.h`, `registry.{h,cpp}` (`installAll(Realm&)`,
filling every class's `WrapperTypeKey::info`), `unclaimed.txt`. **Source list at configure time**: `src/bindings/
CMakeLists.txt` runs `execute_process(COMMAND python3 -I tools/gen/gen_bindings.py --emit-source-list ...)` during
configure, writing `${build}/generated/generated/bindings/sources.cmake` (the per-interface file names), and sets
`CMAKE_CONFIGURE_DEPENDS` on every manifest and IDL file so adding a manifest re-runs configure; file contents are
still generated at build time. Each generated `.cpp` covers one interface to keep compile memory low.

### 6.1 Additions (w3-followups)

- **Trusted Types** are not exposed (ARCHITECTURE.md §19): `TrustedHTML`, `TrustedScript` and `TrustedScriptURL` alternatives
  of a union drop out, so `(TrustedHTML or DOMString)` is a `DOMString` (keeping `[LegacyNullToEmptyString]`), variadics
  included. An interface no manifest implements drops out of a union the same way (`HTMLOrSVGScriptElement` becomes
  `HTMLScriptElement`), which keeps `Document.currentScript` bindable without svg-dom.
- **`[Reflect]`** (HTML §2.6.1, §2.6.2): strings, booleans and numbers reflect as before; `[ReflectDefault]`, `[ReflectRange]`,
  `[ReflectPositive]` and `[ReflectPositiveWithFallback]` add the default, the clamp and the zero rules (the class's own
  C++ member of the IDL name wins when it exists); `Element?` reflects an explicitly set element (stored beside the ARIA
  element references, `html/elements/sections/aria_reflection.h`); any other type (`DOMTokenList`,
  `FrozenArray<Element>?`) is a plain accessor served by the module. A manifest `get`, `set` or `impl` on the member
  replaces the generated reflection, and `"hidden": true` removes a member that webref's IDL has and Chrome lacks.
- **Mixin claims for one includer**: a `partials` entry naming a mixin may carry `"interface": "Document"`; it then applies
  to that includer only (Document's GlobalEventHandlers map to `web::html::documentOn<type>`), and the other includers keep
  the interface claim's own members. `"overrides"` gives per-member overrides without narrowing the claim to those members.
- **@@iterator**: an interface with an indexed property getter, an integer `length` and no `iterable<>`, `maplike<>` or
  `setlike<>` gets `%Array.prototype.values%` as its `@@iterator` (WebIDL §3.7.9), generated.

## 7. Script execution (`script/`)

```cpp
struct ModuleSource { std::optional<url::URL> url; String inlineText; url::URL baseURL; };   // url or inline text
struct ModuleFetchOptions { loader::CredentialsMode credentials; String integrity; String nonce;
                            loader::ReferrerPolicy referrerPolicy; bool parserInserted; };
class ModuleScript : public RefCounted<ModuleScript> { public: virtual bool hasParseError() const = 0; const JSValueSlot& errorValue() const; };  // as built
// dom::ScriptHost (wave 0, dom/document.h) after review:
class ScriptHost {
 public:
  virtual bool scriptingEnabled() const = 0;
  virtual bool runClassicScript(Document&, const String& source, const url::URL& sourceUrl, int startLine,
                                bool mutedErrors) = 0;
  virtual void fetchModuleGraph(Document&, const ModuleSource&, const ModuleFetchOptions&,
                                std::function<void(RefPtr<ModuleScript>)> ready) = 0;   // async; null on fetch failure
  virtual void evaluateModuleScript(Document&, ModuleScript&) = 0;
  virtual void registerImportMap(Document&, const String& json, const url::URL& baseURL) = 0;
  virtual RefPtr<EventListener> createAttributeEventHandler(Element&, const AtomicString& type, const String& body,
                                                            const url::URL&, int line) = 0;
  virtual std::optional<String> runJavascriptUrl(Document&, const String& source) = 0;
  virtual void documentDetached(Document&) = 0;
  virtual void performMicrotaskCheckpoint() = 0;
  virtual void reportException(Document&, const String& message, const url::URL&, int line, int column) = 0;
};
class ScriptHostImpl final : public dom::ScriptHost { /* js-script-execution */ };
```

- **Classic scripts**: `JS_Eval` with the source URL and `JSEvalOptions.line_num = startLine` (inline scripts report
  correct positions); errors reported as `ErrorEvent` on the window (muted errors give "Script error."). Ordering of
  parser-inserted, `async`, `defer`, in-order-asap and dynamically inserted scripts is `html::ScriptRunner`'s job
  (ARCHITECTURE.md §3.10); it calls these entry points at the right time.
- **Modules**: QuickJS's loader is synchronous, so the graph is fetched **before** evaluation. `fetchModuleGraph`
  fetches the root through `loader::ResourceFetcher` (CORS mode, strict MIME check for the JavaScript MIME family,
  integrity), then a small import/export specifier scanner extracts static `import`/`export ... from` specifiers and
  their import attributes and prefetches every dependency asynchronously into the per-realm module map keyed by
  (URL, type attribute) (QuickJS distinguishes attributes, quickjs.c:30826); when the graph is complete, `ready`
  fires (as a task). The synchronous `JSModuleLoaderFunc2` then only serves from the map. Specifiers not in the map
  (dynamic `import()` of computed URLs, or anything the scanner missed) fall back to `ResourceFetcher::fetchSync`;
  virtual time hides the stall. Resolution (import maps with scopes and integrity; `registerImportMap` merges per
  HTML's "merge existing and new import maps") happens in the normalizer installed with `JS_SetModuleNormalizeFunc2`.
  JSON modules (`with { type: "json" }`) and CSS module scripts (`with { type: "css" }` -> `CSSStyleSheet`), dynamic
  `import()`, `import.meta.url`/`resolve()`, top-level await, cycle handling via QuickJS's module records.
- **Event handler attributes** (HTML §8.1.8.1): compiled lazily on first dispatch, in sloppy mode, from the source
  `(function(){with(document){with(form){with(element){return function onclick(event){BODY\n}}}}})` where `form` is
  the form owner (omitted when none) and the name and parameters follow the handler (`onerror` on Window/body:
  `(event, source, lineno, colno, error)`); `JSEvalOptions.line_num` = the attribute's line minus the prologue lines;
  the outer function is called once with `document`, form owner and element bound, and the result is invoked with
  `this` = the element (or Window for body/frameset window-reflecting handlers, whose scope chain is document then
  global). Depends on `[Unscopable]` for correct name lookup.
- **Execution-context stack** (ScriptHostImpl): pushed by `runClassicScript`, module evaluation, callback invocation and
  event handler invocation; popped in "clean up after running script". It provides `Realm::entry()` (bottom of the
  current stack segment) and `Realm::incumbent()` (approximated by entry), used by `location` setters (parse relative
  to the entry settings object), `postMessage` source and `window.open` base URL. A microtask checkpoint runs when
  the depth returns to 0.
- **Microtasks** (ARCHITECTURE.md §8.3): one FIFO queue. js installs `EventLoop::setMicrotaskEnqueuer`, which turns each
  C++ microtask into a QuickJS job (`JS_EnqueueJob` with a trampoline whose argument indexes a side table of Tasks);
  JS `queueMicrotask` enqueues directly. The checkpoint loops `JS_ExecutePendingJob` until empty, then reports
  rejected promises (`JS_SetHostPromiseRejectionTracker`; `unhandledrejection`/`rejectionhandled`).
- Time limits: the interrupt handler aborts scripts that exceed `PageSettings::scriptTimeLimit` (headless default 10 s).

## 8. Structured serialization (`structured_clone.h`)

`StructuredSerializer::serialize(JSContext*, JSValueConst, std::vector<transferables>, ExceptionState&) ->
SerializedScriptValue` and `deserialize(Realm&, const SerializedScriptValue&)` per HTML §2.7: primitives, wrappers of
primitives, Date, RegExp, ArrayBuffer (transfer via `JS_DetachArrayBuffer`), views, Map, Set, Array, plain objects,
Error types, BigInt, and platform objects marked `[Serializable]` through `WrapperTypeInfo::serializable` (Blob, File,
FileList, ImageData, ImageBitmap, DOMPoint, DOMRect, DOMMatrix, DOMQuad, DOMException; CryptoKey excluded) and
`[Transferable]` ones (MessagePort, ArrayBuffer, ImageBitmap, ReadableStream/WritableStream/TransformStream,
OffscreenCanvas). `SerializedScriptValue` is ThreadSafeRefCounted and runtime-independent, so worker and page runtimes
exchange it. Used by postMessage, history state, `structuredClone`, IndexedDB, BroadcastChannel.

## 9. JavaScript compiled out

`no_js.cpp` provides `ScriptHostImpl` with `scriptingEnabled() == false`, `Runtime`/`Realm` types that are inert (so
browser code compiles unchanged), no-op ScriptHooks (JSValueSlots stay empty), and `structuredClone` support for C++
callers only. The bindings module is absent.

## 10. Binding tests

`tests/bindings/<area>/*.js` run inside a page by `html_render --script-test file.js [page]` (real from wave 0): the
harness (`tests/bindings/harness.js`, seeded in wave 0 and completed by bindings-generator) provides `test(name, fn)`,
`promise_test`, `async_test`, `assert_equals`, `assert_true`, `assert_false`, `assert_throws_dom`, `assert_throws_js`,
`assert_array_equals` (testharness.js-compatible subset), prints `PASS`/`FAIL` lines; html_render exits 1 on any FAIL
or when zero tests ran. Until browser-core lands, the wave-0 bootstrap globals (`src/js/bootstrap/`: `window`,
`self`, `globalThis`; `setTimeout`/`clearTimeout`/`setInterval`/`clearInterval` on the virtual-time loop; every
`console` method writing to stderr) are installed after the generated registry and skip names it already defined.
`tests/bindings/CMakeLists.txt` registers one CTest `bindings_<dir>` per directory.
