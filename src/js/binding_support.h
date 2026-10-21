// Conversion and helper API used by generated bindings (docs/design/js.md §5,
// WebIDL §3.2). Internal header (src/js, src/bindings).
//
// Every conversion that can fail records the exception in `es` (or leaves a
// JS exception pending and records Kind::JSException) and returns a neutral
// value; generated code checks es.hadException() and returns
// throwIfException(). Promise-returning operations never throw: a set
// ExceptionState becomes a rejected promise (WebIDL §3.6.9).
//
// Generated C functions open a BindingCallScope (js/wrapper.h) first: it
// makes Realm::current() the function's realm and applies pending wrapper
// re-homing when the call returns.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "base/atomic_string.h"
#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/promise.h"
#include "base/string.h"
#include "dom/custom_elements.h"
#include "js/async_iterator.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"

namespace web::js {

// --- IDL conversions (WebIDL §3.2) ---------------------------------------------------
enum class IntegerConversion : uint8_t { Normal, EnforceRange, Clamp };
enum class NullHandling : uint8_t { Default, LegacyNullToEmptyString };

bool toBoolean(JSContext* ctx, JSValueConst v, ExceptionState& es);
int8_t toByte(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
uint8_t toOctet(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
int16_t toShort(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
uint16_t toUnsignedShort(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
int32_t toLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
uint32_t toUnsignedLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
int64_t toLongLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
uint64_t toUnsignedLongLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es);
// `restricted`: double / float reject NaN and infinities (TypeError);
// unrestricted double / float accept them.
double toDouble(JSContext* ctx, JSValueConst v, bool restricted, ExceptionState& es);
float toFloat(JSContext* ctx, JSValueConst v, bool restricted, ExceptionState& es);
String toDOMString(JSContext* ctx, JSValueConst v, ExceptionState& es, NullHandling n = NullHandling::Default);
String toUSVString(JSContext* ctx, JSValueConst v, ExceptionState& es);
std::string toByteString(JSContext* ctx, JSValueConst v, ExceptionState& es);
AtomicString toAtomicString(JSContext* ctx, JSValueConst v, ExceptionState& es);
ScriptValue toScriptValue(JSContext* ctx, JSValueConst v);  // `any` / `object`

// sequence<T> through the iterable protocol (WebIDL §3.2.18): `convert`
// converts one element.
template <class T, class F>
std::vector<T> toSequence(JSContext* ctx, JSValueConst v, F convert, ExceptionState& es);
// record<String, T> (WebIDL §3.2.19).
template <class T, class F>
std::vector<std::pair<String, T>> toRecord(JSContext* ctx, JSValueConst v, F convert, ExceptionState& es);
// Iterates `v` with the iterable protocol, calling `each(element)` (which
// returns false to stop with an exception recorded). Returns false on error.
bool iterate(JSContext* ctx, JSValueConst v, bool (*each)(JSContext*, JSValueConst, void*), void* data,
             ExceptionState& es);
bool forEachOwnEnumerableProperty(JSContext* ctx, JSValueConst v,
                                  bool (*each)(JSContext*, JSAtom, JSValueConst, void*), void* data,
                                  ExceptionState& es);

// --- buffer sources ------------------------------------------------------------------
enum class BufferMode : uint8_t { Copy, InPlace, Transfer };  // manifest "bufferMode"
// The JS view object, its element type and a mutable span valid for the
// duration of the call (bufferMode "inPlace": crypto.getRandomValues,
// TextEncoder.encodeInto, ReadableStreamBYOBReader.read).
struct ArrayBufferViewRef {
  JSValueConst object = JS_UNDEFINED;  // the view (or ArrayBuffer) itself, not counted
  int elementType = -1;                // JSTypedArrayEnum, -1 for DataView / ArrayBuffer
  std::span<uint8_t> bytes;
};
Bytes toBytes(JSContext* ctx, JSValueConst v, ExceptionState& es);  // BufferSource copy (default)
std::optional<ArrayBufferViewRef> toArrayBufferViewRef(JSContext* ctx, JSValueConst v, ExceptionState& es);
// bufferMode "transfer": copies out the bytes and detaches the ArrayBuffer
// (JS_DetachArrayBuffer).
Bytes transferArrayBuffer(JSContext* ctx, JSValueConst v, ExceptionState& es);

// --- return conversions --------------------------------------------------------------
JSValue toJS(JSContext* ctx, bool v);
JSValue toJS(JSContext* ctx, int32_t v);
JSValue toJS(JSContext* ctx, uint32_t v);
JSValue toJS(JSContext* ctx, int64_t v);
JSValue toJS(JSContext* ctx, uint64_t v);
JSValue toJS(JSContext* ctx, double v);  // -0 preserved
JSValue toJS(JSContext* ctx, const String& v, bool nullable = false);  // null String -> null if nullable, else ""
JSValue toJS(JSContext* ctx, const AtomicString& v, bool nullable = false);
JSValue toJS(JSContext* ctx, const ScriptValue& v);
JSValue toJS(JSContext* ctx, const JSValueSlot& v);
JSValue toJSBytes(JSContext* ctx, ByteSpan bytes);  // a new ArrayBuffer
// The bridged JS promise of `promise` (same object for the same web::Promise;
// JS_NewPromiseCapability on first conversion; promise_bridge.cpp).
JSValue toJSPromise(Realm& realm, Promise& promise);
// A PromiseValue settled value converted for Promise<T> resolution.
JSValue toJS(Realm& realm, const PromiseValue& value);
JSValue toJSFrozenArray(JSContext* ctx, std::vector<JSValue> elements);  // takes ownership of elements
// [SameObject]: the cached value in wrapper slot `index`, created by `create`.
JSValue sameObject(JSContext* ctx, JSValueConst thisWrapper, unsigned index, JSValue (*create)(JSContext*, void*),
                   void* data);

// --- this conversion -----------------------------------------------------------------
// The platform object of `thisValue` for an operation of `expected`; for
// [Global] interfaces, undefined `this` is the current realm's global and the
// global -> Realm map is consulted first (js.md §2 step 4).
ScriptWrappable* thisObject(JSContext* ctx, JSValueConst thisValue, const WrapperTypeInfo* expected,
                            ExceptionState& es);

// --- iterables (js.md §5, WebIDL §3.7.9-§3.7.12) -------------------------------------
enum class IterationKind : uint8_t { Keys, Values, Entries };
// A default iterator object over `thisWrapper` that calls `step(native,
// index, kind, &done)` on every next() (re-reading the live object, as
// Blink); its prototype is the "<Interface> Iterator" object of the
// wrapper's interface (%IteratorPrototype% child, WebIDL §3.7.10.1).
using IteratorStep = JSValue (*)(JSContext*, ScriptWrappable& native, uint32_t index, IterationKind kind, bool* done);
JSValue createIterator(JSContext* ctx, JSValueConst thisWrapper, IterationKind kind, IteratorStep step);

// Value iterable<V> (an interface with an indexed property getter and a
// length): entries / keys / values / forEach / @@iterator are the
// %Array.prototype% functions (WebIDL §3.7.9), so every next() re-reads
// length and the item.
void installValueIterable(Realm& realm, JSValueConst prototype);

// Pair iterable<K, V>: the generator binds `size_t pairCount() const;
// std::pair<K, V> pairAt(size_t) const` through these ops (re-read on every
// next(): live Headers, FormData, URLSearchParams).
struct PairIterableOps {
  size_t (*count)(ScriptWrappable&);
  // New references in *key / *value; false with an exception pending.
  bool (*pair)(JSContext*, ScriptWrappable&, size_t index, JSValue* key, JSValue* value);
};
// Defines entries, keys, values, forEach and @@iterator (= entries) on the
// interface prototype (WebIDL §3.7.9.1-§3.7.9.4).
void installPairIterable(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface,
                         const PairIterableOps& ops);

// setlike<T> (WebIDL §3.7.12) over a C++-owned ordered set (CustomStateSet,
// FontFaceSet, Highlight): `entryAt` re-reads the live set on every step.
// The mutators are null for a readonly setlike. Return values: 1 / 0, -1
// with an exception pending (or recorded in es by the converter).
struct SetlikeOps {
  size_t (*size)(ScriptWrappable&);
  JSValue (*entryAt)(JSContext*, ScriptWrappable&, size_t index);  // new reference or JS_EXCEPTION
  int (*has)(JSContext*, ScriptWrappable&, JSValueConst value);
  int (*add)(JSContext*, ScriptWrappable&, JSValueConst value);
  int (*remove)(JSContext*, ScriptWrappable&, JSValueConst value);  // 1 when it was present
  int (*clear)(JSContext*, ScriptWrappable&);
};
void installSetlike(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface, const SetlikeOps& ops);

// maplike<K, V> (WebIDL §3.7.11): HighlightRegistry, StylePropertyMap-like.
struct MaplikeOps {
  size_t (*size)(ScriptWrappable&);
  bool (*entryAt)(JSContext*, ScriptWrappable&, size_t index, JSValue* key, JSValue* value);
  JSValue (*get)(JSContext*, ScriptWrappable&, JSValueConst key);  // undefined when absent, JS_EXCEPTION
  int (*has)(JSContext*, ScriptWrappable&, JSValueConst key);
  int (*set)(JSContext*, ScriptWrappable&, JSValueConst key, JSValueConst value);
  int (*remove)(JSContext*, ScriptWrappable&, JSValueConst key);
  int (*clear)(JSContext*, ScriptWrappable&);
};
void installMaplike(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface, const MaplikeOps& ops);

// async iterable<V> (WebIDL §3.7.10.2-§3.7.10.3): values() and
// @@asyncIterator call `create` (the C++ createAsyncIterator(args...));
// next() / return() follow the spec's ongoing-promise chaining.
// AsyncIteratorSource::next() resolves with the next value, or with
// PromiseNull to end the iteration (a JS null chunk is a JSValueSlot).
struct AsyncIterableOps {
  RefPtr<AsyncIteratorSource> (*create)(JSContext*, ScriptWrappable&, int argc, JSValueConst* argv,
                                        ExceptionState&);
  bool hasReturn;  // the IDL declares asynchronous iterator return steps
};
void installAsyncIterable(Realm& realm, JSValueConst prototype, const WrapperTypeInfo& interface,
                          const AsyncIterableOps& ops);

// --- legacy platform objects (WebIDL §3.9) ---------------------------------------------
// Named and indexed properties through QuickJS exotic methods. The getters
// return 1 (found, *out set to a new reference), 0 (not a supported
// property) or -1 (exception pending). Setters and the deleter record
// exceptions in `es`; the deleter returns false when the deletion failed.
// Lookups take the per-runtime atom cache (no string conversion per access),
// a numeric-index fast path, and, without [LegacyOverrideBuiltIns], the
// prototype chain first (cached per atom), so `collection.length` and
// `document.getElementById` never reach the C++ named lookup.
struct LegacyPlatformObjectOps {
  int (*indexedGet)(JSContext*, ScriptWrappable&, uint32_t index, JSValue* out);  // null: no indexed getter
  uint32_t (*indexedLength)(ScriptWrappable&);                                    // supported indices are [0, n)
  bool (*indexedSet)(JSContext*, ScriptWrappable&, uint32_t index, JSValueConst value, ExceptionState&);
  int (*namedGet)(JSContext*, ScriptWrappable&, const AtomicString& name, JSValue* out);  // null: no named getter
  std::vector<AtomicString> (*supportedNames)(ScriptWrappable&);
  bool (*namedSet)(JSContext*, ScriptWrappable&, const AtomicString& name, JSValueConst value, ExceptionState&);
  bool (*namedDelete)(JSContext*, ScriptWrappable&, const AtomicString& name, ExceptionState&);
  bool overrideBuiltIns;             // [LegacyOverrideBuiltIns]
  bool unenumerableNamedProperties;  // [LegacyUnenumerableNamedProperties]
};
int legacyGetOwnProperty(JSContext* ctx, JSPropertyDescriptor* desc, JSValueConst obj, JSAtom prop,
                         const LegacyPlatformObjectOps& ops);
int legacyGetOwnPropertyNames(JSContext* ctx, JSPropertyEnum** tab, uint32_t* len, JSValueConst obj,
                              const LegacyPlatformObjectOps& ops);
int legacyDeleteProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, const LegacyPlatformObjectOps& ops);
int legacyDefineOwnProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, JSValueConst value, JSValueConst getter,
                            JSValueConst setter, int flags, const LegacyPlatformObjectOps& ops);
int legacySetProperty(JSContext* ctx, JSValueConst obj, JSAtom prop, JSValueConst value, JSValueConst receiver,
                      int flags, const LegacyPlatformObjectOps& ops);

// The exotic table of one interface: `.exotic = &LegacyPlatformExotic<kOps>::methods`.
template <const LegacyPlatformObjectOps& Ops>
struct LegacyPlatformExotic {
  static int getOwnProperty(JSContext* c, JSPropertyDescriptor* d, JSValueConst o, JSAtom p) {
    return legacyGetOwnProperty(c, d, o, p, Ops);
  }
  static int getOwnPropertyNames(JSContext* c, JSPropertyEnum** t, uint32_t* n, JSValueConst o) {
    return legacyGetOwnPropertyNames(c, t, n, o, Ops);
  }
  static int deleteProperty(JSContext* c, JSValueConst o, JSAtom p) { return legacyDeleteProperty(c, o, p, Ops); }
  static int defineOwnProperty(JSContext* c, JSValueConst o, JSAtom p, JSValueConst v, JSValueConst g,
                               JSValueConst s, int f) {
    return legacyDefineOwnProperty(c, o, p, v, g, s, f, Ops);
  }
  static int setProperty(JSContext* c, JSValueConst o, JSAtom p, JSValueConst v, JSValueConst r, int f) {
    return legacySetProperty(c, o, p, v, r, f, Ops);
  }
  // [[Set]] is overridden only when a setter exists (WebIDL §3.9.2);
  // otherwise QuickJS's ordinary path through get_own_property applies.
  static inline const JSClassExoticMethods methods = {
      getOwnProperty, getOwnPropertyNames, deleteProperty, defineOwnProperty, nullptr, nullptr,
      (Ops.indexedSet || Ops.namedSet) ? setProperty : nullptr};
};

// --- [CEReactions] (HTML §4.13.6) --------------------------------------------------------
// Generated code wraps a [CEReactions] operation or setter in this scope: an
// element queue is pushed for the call and its reactions run when it ends.
using CEReactionsScope = dom::CEReactionsScope;

// --- operation helpers ---------------------------------------------------------------
JSValue throwNotEnoughArguments(JSContext* ctx, const char* operation, int required, int given);
JSValue throwIllegalInvocation(JSContext* ctx);
// Turns `es` into a rejected promise for promise-returning operations.
JSValue rejectedPromiseFromException(JSContext* ctx, ExceptionState& es);

// --- template definitions ------------------------------------------------------------
template <class T, class F>
std::vector<T> toSequence(JSContext* ctx, JSValueConst v, F convert, ExceptionState& es) {
  std::vector<T> out;
  struct Data {
    std::vector<T>* out;
    F* convert;
    ExceptionState* es;
  } data{&out, &convert, &es};
  iterate(
      ctx, v,
      [](JSContext* c, JSValueConst element, void* p) {
        auto* d = static_cast<Data*>(p);
        d->out->push_back((*d->convert)(c, element, *d->es));
        return !d->es->hadException();
      },
      &data, es);
  if (es.hadException()) out.clear();
  return out;
}

template <class T, class F>
std::vector<std::pair<String, T>> toRecord(JSContext* ctx, JSValueConst v, F convert, ExceptionState& es) {
  std::vector<std::pair<String, T>> out;
  struct Data {
    std::vector<std::pair<String, T>>* out;
    F* convert;
    ExceptionState* es;
  } data{&out, &convert, &es};
  forEachOwnEnumerableProperty(
      ctx, v,
      [](JSContext* c, JSAtom key, JSValueConst value, void* p) {
        auto* d = static_cast<Data*>(p);
        JSValue k = JS_AtomToValue(c, key);  // a Symbol key throws TypeError in ToString
        String name = toDOMString(c, k, *d->es);
        JS_FreeValue(c, k);
        if (d->es->hadException()) return false;
        T converted = (*d->convert)(c, value, *d->es);
        if (d->es->hadException()) return false;
        // WebIDL §3.2.19 step 4.2.4: a later duplicate key replaces the value.
        for (auto& entry : *d->out) {
          if (entry.first == name) {
            entry.second = std::move(converted);
            return true;
          }
        }
        d->out->emplace_back(std::move(name), std::move(converted));
        return true;
      },
      &data, es);
  if (es.hadException()) out.clear();
  return out;
}

}  // namespace web::js
