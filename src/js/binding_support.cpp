// Conversions and helpers for generated bindings (docs/design/js.md §5,
// WebIDL §3.2 "JavaScript type mapping"). Owner after wave 0: js-runtime-gc
// (bindings-generator adds what generated code needs).
#if CPP_HTML_ENABLE_JS

#include "js/binding_support.h"

#include <cmath>
#include <string>

#include "js/promise_bridge.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"

namespace web::js {

namespace {

// Records the exception pending in `ctx` (a getter, valueOf or toString
// threw) so callers stop and propagate it.
void capture(JSContext* ctx, ExceptionState& es) { capturePendingException(ctx, es); }

bool toNumber(JSContext* ctx, JSValueConst v, double& out, ExceptionState& es) {
  if (JS_ToFloat64(ctx, &out, v) < 0) {
    capture(ctx, es);
    return false;
  }
  return true;
}

// WebIDL §3.2.4.10 ConvertToInt(V, bitLength, signedness).
double convertToInt(JSContext* ctx, JSValueConst v, int bitLength, bool isSigned, IntegerConversion c,
                    ExceptionState& es) {
  double x = 0;
  if (!toNumber(ctx, v, x, es)) return 0;
  // Steps 2-3: the bounds.
  double lower, upper;
  if (bitLength == 64) {
    upper = 9007199254740991.0;  // 2^53 - 1
    lower = isSigned ? -9007199254740991.0 : 0;
  } else if (isSigned) {
    lower = -std::ldexp(1.0, bitLength - 1);
    upper = std::ldexp(1.0, bitLength - 1) - 1;
  } else {
    lower = 0;
    upper = std::ldexp(1.0, bitLength) - 1;
  }
  if (x == 0) x = 0;  // step 4: -0 -> +0
  if (c == IntegerConversion::EnforceRange) {  // step 5
    if (!std::isfinite(x)) {
      es.throwTypeError("Value is not of type 'long' (EnforceRange: not finite).");
      return 0;
    }
    x = std::trunc(x);
    if (x < lower || x > upper) {
      es.throwTypeError("Value is outside the range of the IDL integer type (EnforceRange).");
      return 0;
    }
    return x == 0 ? 0 : x;
  }
  if (c == IntegerConversion::Clamp && !std::isnan(x)) {  // step 6: clamp, round half to even
    x = std::min(std::max(x, lower), upper);
    x = std::nearbyint(x);  // default rounding mode: ties to even
    return x == 0 ? 0 : x;
  }
  if (!std::isfinite(x) || x == 0) return 0;  // step 7
  x = std::trunc(x);                          // step 8
  if (bitLength == 64) return x;  // steps 9-10 in integer arithmetic (int64Bits)
  double modulus = std::ldexp(1.0, bitLength);
  x = std::fmod(x, modulus);  // step 9 (exact)
  if (x < 0) x += modulus;
  if (isSigned && x >= std::ldexp(1.0, bitLength - 1)) x -= modulus;  // step 10
  return x;
}

// The 64-bit two's-complement bits of ConvertToInt(V, 64, ...): x mod 2^64
// computed exactly (a double result of the modulo would round).
uint64_t int64Bits(double x) {
  double m = std::fmod(x, 18446744073709551616.0);  // exact; |m| < 2^64, sign of x
  if (m < 0) return uint64_t(0) - static_cast<uint64_t>(-m);
  return static_cast<uint64_t>(m);
}

}  // namespace

// --- IDL conversions --------------------------------------------------------------------

// WebIDL §3.2.2 boolean: ToBoolean never throws.
bool toBoolean(JSContext* ctx, JSValueConst v, ExceptionState&) { return JS_ToBool(ctx, v) > 0; }

int8_t toByte(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  return static_cast<int8_t>(convertToInt(ctx, v, 8, true, c, es));
}
uint8_t toOctet(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  return static_cast<uint8_t>(convertToInt(ctx, v, 8, false, c, es));
}
int16_t toShort(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  return static_cast<int16_t>(convertToInt(ctx, v, 16, true, c, es));
}
uint16_t toUnsignedShort(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  return static_cast<uint16_t>(convertToInt(ctx, v, 16, false, c, es));
}
int32_t toLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  // Fast path: an int32 value converts to itself under every mode.
  if (JS_VALUE_GET_TAG(v) == JS_TAG_INT) return JS_VALUE_GET_INT(v);
  return static_cast<int32_t>(convertToInt(ctx, v, 32, true, c, es));
}
uint32_t toUnsignedLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  return static_cast<uint32_t>(convertToInt(ctx, v, 32, false, c, es));
}
int64_t toLongLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  return static_cast<int64_t>(int64Bits(convertToInt(ctx, v, 64, true, c, es)));
}
uint64_t toUnsignedLongLong(JSContext* ctx, JSValueConst v, IntegerConversion c, ExceptionState& es) {
  return int64Bits(convertToInt(ctx, v, 64, false, c, es));
}

// WebIDL §3.2.6-§3.2.9: double / unrestricted double.
double toDouble(JSContext* ctx, JSValueConst v, bool restricted, ExceptionState& es) {
  double x = 0;
  if (!toNumber(ctx, v, x, es)) return 0;
  if (restricted && !std::isfinite(x)) {
    es.throwTypeError("The provided double value is non-finite.");
    return 0;
  }
  return x;
}

// WebIDL §3.2.5 float: rounds to the nearest float; restricted rejects values
// that are, or round to, infinity or NaN.
float toFloat(JSContext* ctx, JSValueConst v, bool restricted, ExceptionState& es) {
  double x = 0;
  if (!toNumber(ctx, v, x, es)) return 0;
  float y = static_cast<float>(x);
  if (restricted && (!std::isfinite(x) || !std::isfinite(y))) {
    es.throwTypeError("The provided float value is non-finite.");
    return 0;
  }
  return y;
}

// WebIDL §3.2.10 DOMString (with [LegacyNullToEmptyString], §3.3.10).
String toDOMString(JSContext* ctx, JSValueConst v, ExceptionState& es, NullHandling n) {
  if (n == NullHandling::LegacyNullToEmptyString && JS_IsNull(v)) return String("");
  std::optional<String> s = toStringValue(ctx, v);  // ToString: a Symbol throws TypeError
  if (!s) {
    capture(ctx, es);
    return String();
  }
  return *s;
}

// WebIDL §3.2.12 USVString: lone surrogates become U+FFFD.
String toUSVString(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  String s = toDOMString(ctx, v, es);
  return es.hadException() ? String() : s.toWellFormed();
}

// WebIDL §3.2.11 ByteString: TypeError for any code unit above 0xFF.
std::string toByteString(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  String s = toDOMString(ctx, v, es);
  if (es.hadException()) return {};
  std::string out;
  out.reserve(s.length());
  for (char16_t c : s.view()) {
    if (c > 0xFF) {
      es.throwTypeError("Value is not a valid ByteString.");
      return {};
    }
    out.push_back(static_cast<char>(c));
  }
  return out;
}

AtomicString toAtomicString(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  String s = toDOMString(ctx, v, es);
  return es.hadException() ? AtomicString() : AtomicString(s);
}

ScriptValue toScriptValue(JSContext* ctx, JSValueConst v) { return copyValue(ctx, v); }

// WebIDL §3.2.18 "create a sequence from an iterable" (steps of
// GetIterator / IteratorStep on @@iterator).
bool iterate(JSContext* ctx, JSValueConst v, bool (*each)(JSContext*, JSValueConst, void*), void* data,
             ExceptionState& es) {
  if (!JS_IsObject(v)) {
    es.throwTypeError("The provided value cannot be converted to a sequence.");
    return false;
  }
  JSAtom atom = wellKnownSymbol(ctx, "iterator");
  JSValue method = JS_GetProperty(ctx, v, atom);
  JS_FreeAtom(ctx, atom);
  if (JS_IsException(method)) {
    capture(ctx, es);
    return false;
  }
  if (!JS_IsFunction(ctx, method)) {
    JS_FreeValue(ctx, method);
    es.throwTypeError("The object must have a callable @@iterator property.");
    return false;
  }
  JSValue iterator = JS_Call(ctx, method, v, 0, nullptr);
  JS_FreeValue(ctx, method);
  if (JS_IsException(iterator)) {
    capture(ctx, es);
    return false;
  }
  JSValue next = JS_GetPropertyStr(ctx, iterator, "next");
  bool ok = !JS_IsException(next);
  if (!ok) capture(ctx, es);
  // A hostile iterator can run forever; the interrupt handler bounds it.
  while (ok) {
    JSValue result = JS_Call(ctx, next, iterator, 0, nullptr);
    if (JS_IsException(result) || !JS_IsObject(result)) {
      if (JS_IsException(result))
        capture(ctx, es);
      else
        es.throwTypeError("Iterator result is not an object.");
      JS_FreeValue(ctx, result);
      ok = false;
      break;
    }
    JSValue done = JS_GetPropertyStr(ctx, result, "done");
    int isDone = JS_IsException(done) ? -1 : JS_ToBool(ctx, done);
    JS_FreeValue(ctx, done);
    if (isDone != 0) {
      if (isDone < 0) {
        capture(ctx, es);
        ok = false;
      }
      JS_FreeValue(ctx, result);
      break;
    }
    JSValue value = JS_GetPropertyStr(ctx, result, "value");
    JS_FreeValue(ctx, result);
    if (JS_IsException(value)) {
      capture(ctx, es);
      ok = false;
      break;
    }
    bool more = each(ctx, value, data);
    JS_FreeValue(ctx, value);
    if (!more) {
      ok = false;
      break;
    }
  }
  JS_FreeValue(ctx, next);
  JS_FreeValue(ctx, iterator);
  return ok && !es.hadException();
}

// WebIDL §3.2.19 record<K, V>: own property keys in [[OwnPropertyKeys]]
// order, enumerable ones only.
bool forEachOwnEnumerableProperty(JSContext* ctx, JSValueConst v,
                                  bool (*each)(JSContext*, JSAtom, JSValueConst, void*), void* data,
                                  ExceptionState& es) {
  if (JS_IsUndefined(v) || JS_IsNull(v)) return true;  // step 1: empty record
  if (!JS_IsObject(v)) {
    es.throwTypeError("The provided value cannot be converted to a record.");
    return false;
  }
  JSPropertyEnum* tab = nullptr;
  uint32_t length = 0;
  if (JS_GetOwnPropertyNames(ctx, &tab, &length, v, JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0) {
    capture(ctx, es);
    return false;
  }
  bool ok = true;
  for (uint32_t i = 0; ok && i < length; ++i) {
    JSPropertyDescriptor desc;
    int found = JS_GetOwnProperty(ctx, &desc, v, tab[i].atom);
    if (found < 0) {
      capture(ctx, es);
      ok = false;
      break;
    }
    if (found == 0) continue;
    bool enumerable = desc.flags & JS_PROP_ENUMERABLE;
    JS_FreeValue(ctx, desc.value);
    JS_FreeValue(ctx, desc.getter);
    JS_FreeValue(ctx, desc.setter);
    if (!enumerable) continue;
    JSValue value = JS_GetProperty(ctx, v, tab[i].atom);
    if (JS_IsException(value)) {
      capture(ctx, es);
      ok = false;
      break;
    }
    ok = each(ctx, tab[i].atom, value, data);
    JS_FreeValue(ctx, value);
  }
  JS_FreePropertyEnum(ctx, tab, length);
  return ok && !es.hadException();
}

// --- buffer sources (WebIDL §3.2.25-§3.2.27) --------------------------------------------

std::optional<ArrayBufferViewRef> toArrayBufferViewRef(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  ArrayBufferViewRef ref;
  ref.object = v;
  if (JS_IsArrayBuffer(v)) {
    size_t size = 0;
    uint8_t* data = JS_GetArrayBuffer(ctx, &size, v);
    if (data) ref.bytes = std::span<uint8_t>(data, size);
    // A detached buffer holds no bytes (WebIDL "get a copy of the bytes held
    // by the buffer source"): JS_GetArrayBuffer's TypeError is dropped.
    if (!data && JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
    return ref;
  }
  if (JS_GetTypedArrayType(v) >= 0) {
    size_t offset = 0, length = 0, perElement = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(ctx, v, &offset, &length, &perElement);
    if (JS_IsException(buffer)) {
      capture(ctx, es);
      return std::nullopt;
    }
    size_t size = 0;
    uint8_t* data = JS_GetArrayBuffer(ctx, &size, buffer);
    if (!data && JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, buffer);
    ref.elementType = JS_GetTypedArrayType(v);
    if (data && offset + length <= size) ref.bytes = std::span<uint8_t>(data + offset, length);
    return ref;
  }
  if (JS_IsDataView(v)) {
    // The view's internal slots (WebIDL §3.2.26), never script-replaced
    // getters. A detached view, like a detached buffer, holds no bytes.
    JSValue buffer = JS_UNDEFINED;
    double offset = 0, length = 0;
    if (!dataViewSlots(ctx, v, &buffer, &offset, &length)) {
      JS_FreeValue(ctx, JS_GetException(ctx));
      return ref;
    }
    size_t size = 0;
    uint8_t* data = JS_GetArrayBuffer(ctx, &size, buffer);
    if (!data && JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, buffer);
    if (data && offset >= 0 && length >= 0 && offset + length <= static_cast<double>(size))
      ref.bytes = std::span<uint8_t>(data + static_cast<size_t>(offset), static_cast<size_t>(length));
    return ref;
  }
  es.throwTypeError("The provided value is not of type '(ArrayBuffer or ArrayBufferView)'.");
  return std::nullopt;
}

bool dataViewSlots(JSContext* ctx, JSValueConst view, JSValue* buffer, double* offset, double* length) {
  *buffer = JS_UNDEFINED;
  Realm* realm = realmFor(ctx);
  if (!realm || !realm->isAlive() || !JS_IsDataView(view)) {
    JS_ThrowTypeError(ctx, "The provided value is not a DataView.");
    return false;
  }
  const Realm::State& st = realm->state();
  JSValue b = JS_Call(ctx, st.intrinsic(Intrinsic::DataViewBufferGetter), view, 0, nullptr);
  if (JS_IsException(b)) return false;
  JSValue o = JS_Call(ctx, st.intrinsic(Intrinsic::DataViewByteOffsetGetter), view, 0, nullptr);
  JSValue l = JS_IsException(o) ? JS_EXCEPTION : JS_Call(ctx, st.intrinsic(Intrinsic::DataViewByteLengthGetter), view, 0, nullptr);
  bool ok = !JS_IsException(o) && !JS_IsException(l) && JS_ToFloat64(ctx, offset, o) == 0 &&
            JS_ToFloat64(ctx, length, l) == 0;
  JS_FreeValue(ctx, o);
  JS_FreeValue(ctx, l);
  if (!ok) {
    JS_FreeValue(ctx, b);
    return false;
  }
  *buffer = b;
  return true;
}

Bytes toBytes(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  std::optional<ArrayBufferViewRef> ref = toArrayBufferViewRef(ctx, v, es);
  if (!ref) return {};
  return Bytes(ref->bytes.begin(), ref->bytes.end());
}

Bytes transferArrayBuffer(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  if (!JS_IsArrayBuffer(v)) {
    es.throwTypeError("The provided value is not of type 'ArrayBuffer'.");
    return {};
  }
  Bytes bytes = toBytes(ctx, v, es);
  if (!es.hadException()) JS_DetachArrayBuffer(ctx, v);
  return bytes;
}

// --- return conversions -----------------------------------------------------------------

JSValue toJS(JSContext* ctx, bool v) { return JS_NewBool(ctx, v); }
JSValue toJS(JSContext* ctx, int32_t v) { return JS_NewInt32(ctx, v); }
JSValue toJS(JSContext* ctx, uint32_t v) { return JS_NewUint32(ctx, v); }
JSValue toJS(JSContext* ctx, int64_t v) { return JS_NewInt64(ctx, v); }
JSValue toJS(JSContext* ctx, uint64_t v) { return JS_NewFloat64(ctx, static_cast<double>(v)); }
JSValue toJS(JSContext* ctx, double v) { return JS_NewFloat64(ctx, v); }  // keeps -0

JSValue toJS(JSContext* ctx, const String& v, bool nullable) {
  if (v.isNull() && nullable) return JS_NULL;
  return newString(ctx, v);
}

JSValue toJS(JSContext* ctx, const AtomicString& v, bool nullable) { return toJS(ctx, v.string(), nullable); }
JSValue toJS(JSContext* ctx, const ScriptValue& v) { return dupSlot(ctx, v.slot()); }
JSValue toJS(JSContext* ctx, const JSValueSlot& v) { return dupSlot(ctx, v); }

JSValue toJSBytes(JSContext* ctx, ByteSpan bytes) { return JS_NewArrayBufferCopy(ctx, bytes.data(), bytes.size()); }

JSValue toJSPromise(Realm& realm, Promise& promise) { return toJS(realm, &promise); }

namespace {
JSValue jsonToJS(JSContext* ctx, const JsonValue& json) {
  std::string text = json.serialize();
  return JS_ParseJSON(ctx, text.c_str(), text.size(), "<json>");
}
}  // namespace

JSValue toJS(Realm& realm, const PromiseValue& value) {
  JSContext* ctx = context(realm);
  struct Visitor {
    Realm& realm;
    JSContext* ctx;
    JSValue operator()(std::monostate) const { return JS_UNDEFINED; }
    JSValue operator()(PromiseNull) const { return JS_NULL; }
    JSValue operator()(bool b) const { return JS_NewBool(ctx, b); }
    JSValue operator()(double d) const { return JS_NewFloat64(ctx, d); }
    JSValue operator()(const String& s) const { return newString(ctx, s); }
    JSValue operator()(const WrappableRef& w) const { return js::toJS(realm, w.object); }
    JSValue operator()(const std::vector<WrappableRef>& list) const {
      JSValue array = JS_NewArray(ctx);
      for (uint32_t i = 0; i < list.size(); ++i) JS_SetPropertyUint32(ctx, array, i, js::toJS(realm, list[i].object));
      return array;
    }
    JSValue operator()(const Bytes& b) const { return JS_NewArrayBufferCopy(ctx, b.data(), b.size()); }
    JSValue operator()(const JsonValue& j) const { return jsonToJS(ctx, j); }
    JSValue operator()(const JSValueSlot& slot) const { return dupSlot(ctx, slot); }
  };
  return std::visit(Visitor{realm, ctx}, value);
}

JSValue toJSFrozenArray(JSContext* ctx, std::vector<JSValue> elements) {
  JSValue array = JS_NewArray(ctx);
  for (uint32_t i = 0; i < elements.size(); ++i) JS_SetPropertyUint32(ctx, array, i, elements[i]);
  JS_FreezeObject(ctx, array);
  return array;
}

// [SameObject] (WebIDL §3.3.20): the value cached in the wrapper's slot.
JSValue sameObject(JSContext* ctx, JSValueConst thisWrapper, unsigned index, JSValue (*create)(JSContext*, void*),
                   void* data) {
  WrapperData* wd = wrapperDataOf(thisWrapper);
  if (!wd || !wd->type || index >= wd->type->sameObjectSlotCount) return create(ctx, data);
  JSValue& slot = wd->sameObjectSlots[index];
  if (JS_IsUndefined(slot)) {
    JSValue created = create(ctx, data);
    if (JS_IsException(created)) return created;
    slot = JS_DupValue(ctx, created);  // counted, marked by gc_mark
    return created;
  }
  return JS_DupValue(ctx, slot);
}

// --- this conversion (WebIDL §3.7.6 step "[Global]", js.md §2 step 4) ---------------------

ScriptWrappable* thisObject(JSContext* ctx, JSValueConst thisValue, const WrapperTypeInfo* expected,
                            ExceptionState& es) {
  Realm* realm = nullptr;
  if (JS_IsUndefined(thisValue) || JS_IsNull(thisValue)) {
    realm = realmFor(ctx);  // [Global]: undefined `this` is the current realm's global
  } else if (JS_IsObject(thisValue)) {
    if (Runtime* rt = runtimeFor(ctx)) realm = rt->realmForGlobal(JS_VALUE_GET_PTR(thisValue));
  }
  if (realm && realm->isAlive() && inheritsFrom(&realm->globalType(), expected)) return &realm->globalObject();
  WrapperData* data = wrapperDataOf(thisValue);
  if (data && inheritsFrom(data->type, expected)) return data->object;
  es.throwTypeError("Illegal invocation");
  return nullptr;
}

// --- operation helpers --------------------------------------------------------------------

JSValue throwNotEnoughArguments(JSContext* ctx, const char* operation, int required, int given) {
  // Chrome's wording: "Failed to execute 'op' ...: 1 argument required, but only 0 present."
  return JS_ThrowTypeError(ctx, "Failed to execute '%s': %d argument%s required, but only %d present.", operation,
                           required, required == 1 ? "" : "s", given);
}

JSValue throwIllegalInvocation(JSContext* ctx) { return JS_ThrowTypeError(ctx, "Illegal invocation"); }

// WebIDL §3.6.9: a promise-returning operation that throws returns a promise
// rejected with the exception instead.
JSValue rejectedPromiseFromException(JSContext* ctx, ExceptionState& es) {
  JSValue funcs[2];
  JSValue promise = JS_NewPromiseCapability(ctx, funcs);
  if (JS_IsException(promise)) return promise;
  JSValue reason = exceptionToValue(ctx, es);
  JSValue r = JS_Call(ctx, funcs[1], JS_UNDEFINED, 1, &reason);
  JS_FreeValue(ctx, r);
  JS_FreeValue(ctx, reason);
  JS_FreeValue(ctx, funcs[0]);
  JS_FreeValue(ctx, funcs[1]);
  return promise;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
