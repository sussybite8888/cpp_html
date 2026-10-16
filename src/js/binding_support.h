// Conversion and helper API used by generated bindings (docs/design/js.md §5,
// WebIDL §3.2). Internal header (src/js, src/bindings).
//
// Every conversion that can fail records the exception in `es` (or leaves a
// JS exception pending and records Kind::JSException) and returns a neutral
// value; generated code checks es.hadException() and returns
// throwIfException(). Promise-returning operations never throw: a set
// ExceptionState becomes a rejected promise (WebIDL §3.6.9).
//
// Wave 0 (w0-js-bindings): the primitive, string, sequence, record, buffer
// and return conversions are real; the iterator objects and the web::Promise
// bridge (identity, settlement) are js-runtime-gc's.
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

// --- iterables (js.md §5) ------------------------------------------------------------
enum class IterationKind : uint8_t { Keys, Values, Entries };
// A default iterator object over `thisWrapper` that calls `next(native, index,
// kind, &done)` on every step (re-reading the live object, as Blink).
using IteratorStep = JSValue (*)(JSContext*, ScriptWrappable& native, uint32_t index, IterationKind kind, bool* done);
JSValue createIterator(JSContext* ctx, JSValueConst thisWrapper, IterationKind kind, IteratorStep step);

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
