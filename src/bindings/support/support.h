// Templates and helpers shared by the generated bindings (docs/design/js.md §1 "support/*.h", §5, §6).
// Internal to src/bindings: the generated files include it after js/binding_support.h.
//
// - Argument holders (Ref, Ptr, OptString) convert implicitly to every C++ parameter form the modules use
//   for one IDL type (T&, T*, RefPtr<T>; const String&, AtomicString, std::optional<String>), so the
//   generated call `self.op(a0, a1, es)` binds to existing classes unchanged.
// - Return conversions are driven by the C++ return type (T*, T&, RefPtr<T>, String, AtomicString,
//   std::optional, std::vector, std::variant, enums and dictionaries through the generated traits), with
//   the IDL type deciding nullability, freezing and ByteString handling.
// - Interface objects (WebIDL §3.7.1), namespace objects (§3.13), legacy factory functions (§3.7.2) and
//   the per-realm interface-object table used for [[Prototype]] chains and [HTMLConstructor].
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "base/atomic_string.h"
#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/promise.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "dom/execution_context.h"
#include "js/binding_support.h"
#include "js/callback.h"
#include "js/custom_element.h"
#include "js/exceptions.h"
#include "js/promise_bridge.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/value.h"
#include "js/wrapper.h"

namespace web::bindings {

// Specialized by the generated <module>/conversions.h for every mapped IDL enumeration:
//   static JSValue toJS(JSContext*, E);
//   static int fromJS(JSContext*, JSValueConst, E&, ExceptionState&);  // 1 ok, 0 not a value, -1 exception
template <class E>
struct EnumTraits;
// Specialized for every mapped IDL dictionary (WebIDL §3.2.17):
//   static bool fromJS(JSContext*, JSValueConst, S&, ExceptionState&);
//   static JSValue toJS(JSContext*, js::Realm&, const S&);   // only for dictionaries used as results
template <class S>
struct DictionaryTraits;

namespace support {

template <class>
inline constexpr bool kDependentFalse = false;
// Makes a call through a lifted free function a dependent expression (`dep<decltype(self)>(f)(args)`), so a
// generated requires-expression over a non-matching call form is false instead of a hard error.
template <class D, class F>
constexpr const F& dep(const F& f) {
  return f;
}
// The first parameter of the fallback declarations a lenient manifest's free functions get (emit.py
// missing_fallback): never constructible from a real argument, so the fallback is never selected.
struct MissingTag {
  MissingTag() = delete;
};

// --- realms and arguments ------------------------------------------------------------------------------

inline JSValueConst arg(int argc, JSValueConst* argv, int i) { return i < argc ? argv[i] : JS_UNDEFINED; }
// WebIDL §3.6.8 / §3.7.6: an optional argument passed as undefined is treated as missing.
inline bool missing(int argc, JSValueConst* argv, int i) { return i >= argc || JS_IsUndefined(argv[i]); }

js::Realm& currentRealm(JSContext* ctx);
// ARCHITECTURE.md §6.2: results are wrapped in the relevant realm of `this` (the current realm for
// statics, constructors and non-wrapper receivers).
js::Realm& relevantRealm(JSContext* ctx, JSValueConst thisValue);
dom::ExecutionContext& executionContext(JSContext* ctx);
// [SecureContext] (HTML §8.1.3.5; file: and http://localhost count) and [Exposed] for one realm.
bool exposedIn(js::Realm& realm, uint32_t exposureMask, bool secureContext);

// Chrome's message prefixes: "Failed to execute 'op' on 'Iface': ", "Failed to read the 'x' property
// from 'Iface': ", "Failed to set the 'x' property on 'Iface': ", "Failed to construct 'Iface': ".
// Prefixes the message of a recorded TypeError/RangeError/DOMException (not of a JS exception).
void prefixException(ExceptionState& es, const char* prefix);
// "Failed to execute 'op' on 'Iface': N argument(s) required, but only M present." (TypeError).
JSValue throwNotEnoughArguments(JSContext* ctx, const char* prefix, int required, int given);
void notEnoughArguments(ExceptionState& es, const char* prefix, int required, int given);
JSValue throwNotSupported(JSContext* ctx, const char* what);

// --- this and interface arguments -------------------------------------------------------------------------

// The native object of `thisValue` for an operation of `type` (js::thisObject: [Global] receivers come
// from the global -> Realm map, undefined `this` is the current global); TypeError "Illegal invocation".
template <class T>
T* thisAs(JSContext* ctx, JSValueConst thisValue, const js::WrapperTypeInfo* type, ExceptionState& es) {
  ScriptWrappable* object = js::thisObject(ctx, thisValue, type, es);
  return object ? static_cast<T*>(object) : nullptr;
}
// The native object of an interface-typed value (WebIDL §3.2.21), including the global objects of live
// realms, or null (no exception recorded) when `value` does not implement `type`.
ScriptWrappable* unwrapInterface(JSContext* ctx, JSValueConst value, const js::WrapperTypeInfo* type);

// A non-null interface argument: binds to T&, T* and RefPtr<T> parameters.
template <class T>
class Ref {
 public:
  Ref() = default;
  explicit Ref(T* p) : p_(p) {}
  operator T&() const { return *p_; }
  operator T*() const { return p_; }
  operator RefPtr<T>() const { return RefPtr<T>(p_); }
  T* get() const { return p_; }

 private:
  T* p_ = nullptr;
};
// A nullable or optional interface argument: binds to T* and RefPtr<T> parameters.
template <class T>
class Ptr {
 public:
  Ptr() = default;
  explicit Ptr(T* p) : p_(p) {}
  Ptr(const RefPtr<T>& p) : p_(p.get()) {}  // NOLINT: the optional-argument converter form (kept alive by its wrapper)
  operator T*() const { return p_; }
  operator RefPtr<T>() const { return RefPtr<T>(p_); }
  T* get() const { return p_; }

 private:
  T* p_ = nullptr;
};
// A nullable or optional string argument: binds to const String& (null String when null/absent),
// AtomicString and std::optional<String> parameters.
class OptString {
 public:
  OptString() = default;
  OptString(String s) : s_(std::move(s)) {}  // NOLINT: implicit, from the converted value
  OptString(const std::optional<String>& s) : s_(s ? *s : String()) {}  // NOLINT: the optional-argument converter form
  operator const String&() const { return s_; }
  operator AtomicString() const { return s_.isNull() ? AtomicString() : AtomicString(s_); }
  operator std::optional<String>() const { return s_.isNull() ? std::nullopt : std::optional<String>(s_); }
  bool isNull() const { return s_.isNull(); }
  const String& get() const { return s_; }

 private:
  String s_;
};

template <class T>
Ref<T> toRef(JSContext* ctx, JSValueConst v, const js::WrapperTypeInfo* type, const char* typeName,
             ExceptionState& es) {
  ScriptWrappable* object = unwrapInterface(ctx, v, type);
  if (!object) {
    es.throwTypeError(String::fromUtf8(std::string("The provided value is not of type '") + typeName + "'."));
    return Ref<T>();
  }
  return Ref<T>(static_cast<T*>(object));
}
template <class T>
Ptr<T> toPtr(JSContext* ctx, JSValueConst v, const js::WrapperTypeInfo* type, const char* typeName,
             ExceptionState& es) {
  if (JS_IsNull(v) || JS_IsUndefined(v)) return Ptr<T>();
  return Ptr<T>(toRef<T>(ctx, v, type, typeName, es).get());
}
template <class T>
RefPtr<T> toRefPtr(JSContext* ctx, JSValueConst v, const js::WrapperTypeInfo* type, const char* typeName,
                   ExceptionState& es) {
  return RefPtr<T>(toPtr<T>(ctx, v, type, typeName, es).get());
}

// --- other argument conversions (WebIDL §3.2) ---------------------------------------------------------

js::ScriptValue toObject(JSContext* ctx, JSValueConst v, ExceptionState& es);   // `object`: TypeError otherwise
js::ScriptValue toSymbol(JSContext* ctx, JSValueConst v, ExceptionState& es);   // `symbol`
js::ScriptValue toBigInt(JSContext* ctx, JSValueConst v, ExceptionState& es);   // `bigint` (ToBigInt)
RefPtr<Promise> toPromise(JSContext* ctx, JSValueConst v, ExceptionState& es);   // Promise<T> (§3.2.23)
// Buffer source types (§3.2.25-§3.2.27). `kinds` is a mask of BufferKind; `allowShared` is
// [AllowShared] (QuickJS has no shared buffers in Window realms, so it only relaxes nothing).
enum BufferKind : uint32_t { kArrayBuffer = 1, kDataView = 2, kTypedArray = 4, kAnyView = 6, kAnyBuffer = 7 };
bool isBufferSource(JSValueConst v, uint32_t kinds, int typedArrayType);
Bytes toBufferBytes(JSContext* ctx, JSValueConst v, uint32_t kinds, int typedArrayType, const char* typeName,
                    ExceptionState& es);
js::ArrayBufferViewRef toBufferRef(JSContext* ctx, JSValueConst v, uint32_t kinds, int typedArrayType,
                                   const char* typeName, ExceptionState& es);
Bytes transferBuffer(JSContext* ctx, JSValueConst v, ExceptionState& es);
// The callable of a callback-function argument (§3.2.20): TypeError unless callable; with
// [LegacyTreatNonObjectAsNull] any non-object is null and any object is accepted.
bool checkCallable(JSContext* ctx, JSValueConst v, bool treatNonObjectAsNull, ExceptionState& es);
// Callback interfaces (§3.2.16): any object.
bool checkCallbackInterface(JSContext* ctx, JSValueConst v, ExceptionState& es);
// GetMethod(V, @@iterator) for union and overload resolution (§3.2.24 step 10, §3.6.8 step 12.6):
// 1 when V has a callable @@iterator, 0 when not, -1 with a JS exception pending (es set).
int hasIteratorMethod(JSContext* ctx, JSValueConst v, ExceptionState& es);
bool isPlatformObject(JSValueConst v);
bool implementsInterface(JSContext* ctx, JSValueConst v, const js::WrapperTypeInfo* type);

// --- return conversions -----------------------------------------------------------------------------------

JSValue byteStringToJS(JSContext* ctx, const std::string& s);  // Latin-1 code units (§3.2.11)

template <class T>
JSValue numberToJS(JSContext* ctx, const T& v) {
  using U = std::remove_cvref_t<T>;
  if constexpr (std::is_same_v<U, bool>) {
    return JS_NewBool(ctx, v);
  } else if constexpr (std::is_enum_v<U>) {
    return numberToJS(ctx, static_cast<std::underlying_type_t<U>>(v));
  } else if constexpr (std::is_floating_point_v<U>) {
    return JS_NewFloat64(ctx, static_cast<double>(v));
  } else if constexpr (std::is_integral_v<U> && std::is_signed_v<U>) {
    return JS_NewInt64(ctx, static_cast<int64_t>(v));
  } else if constexpr (std::is_integral_v<U>) {
    return JS_NewFloat64(ctx, static_cast<double>(v));
  } else {
    static_assert(kDependentFalse<U>, "numeric IDL result: the C++ result is not a number");
    return JS_UNDEFINED;
  }
}

template <class T>
JSValue numberOrNullToJS(JSContext* ctx, const T& v) {
  if constexpr (requires { v.has_value(); *v; }) return v.has_value() ? numberToJS(ctx, *v) : JS_NULL;
  else return numberToJS(ctx, v);
}

// A callback-typed result: the JS callable held by a JS-backed callback object, or null.
template <class T>
JSValue callbackToJS(JSContext* ctx, const T& v) {
  const void* p = nullptr;
  if constexpr (requires { v.get(); }) p = v.get();
  else if constexpr (std::is_pointer_v<std::remove_cvref_t<T>>) p = v;
  else p = &v;
  using Pointee = std::remove_cvref_t<decltype(*v)>;
  if (auto* cb = dynamic_cast<const js::CallbackBase*>(static_cast<const Pointee*>(p)))
    return js::dupSlot(ctx, cb->callable());
  return JS_NULL;
}

// A buffer-source result: Bytes become a new ArrayBuffer (or a Uint8Array when `typeName` names one); a
// script value is returned as is.
JSValue bytesToJS(JSContext* ctx, ByteSpan bytes, const char* typeName);
template <class T>
JSValue bufferToJS(JSContext* ctx, const T& v, const char* typeName) {
  using U = std::remove_cvref_t<T>;
  if constexpr (requires { v.has_value(); *v; }) {
    return v.has_value() ? bufferToJS(ctx, *v, typeName) : JS_NULL;
  } else if constexpr (std::is_same_v<U, js::ScriptValue>) {
    return js::toJS(ctx, v);
  } else if constexpr (requires { v.data(); v.size(); }) {
    return bytesToJS(ctx, ByteSpan(reinterpret_cast<const uint8_t*>(v.data()), v.size()), typeName);
  } else if constexpr (requires { v.get(); }) {  // RefPtr<SharedBuffer>
    return v ? bytesToJS(ctx, ByteSpan(v->data(), v->size()), typeName) : JS_NULL;
  } else {
    static_assert(kDependentFalse<U>, "buffer IDL result: the C++ result is not a byte container");
    return JS_UNDEFINED;
  }
}

template <class T>
JSValue stringToJS(JSContext* ctx, const T& v, bool nullable, bool byteString = false) {
  using U = std::remove_cvref_t<T>;
  if constexpr (std::is_same_v<U, String>) {
    if (v.isNull() && nullable) return JS_NULL;
    return js::newString(ctx, v);
  } else if constexpr (std::is_same_v<U, AtomicString>) {
    return stringToJS(ctx, v.string(), nullable);
  } else if constexpr (std::is_same_v<U, OptString>) {
    return stringToJS(ctx, v.get(), nullable);
  } else if constexpr (std::is_same_v<U, std::string>) {
    return byteString ? byteStringToJS(ctx, v) : js::newStringUtf8(ctx, v);
  } else if constexpr (std::is_same_v<U, std::u16string>) {
    return js::newString(ctx, String(v));
  } else if constexpr (std::is_convertible_v<U, const char*>) {
    return v ? js::newStringUtf8(ctx, v) : (nullable ? JS_NULL : js::newStringUtf8(ctx, ""));
  } else if constexpr (requires { v.has_value(); *v; }) {
    if (!v.has_value()) return nullable ? JS_NULL : js::newStringUtf8(ctx, "");
    return stringToJS(ctx, *v, nullable, byteString);
  } else {
    static_assert(kDependentFalse<U>, "string IDL result: the C++ result is not a string");
    return JS_UNDEFINED;
  }
}

template <class T>
ScriptWrappable* asWrappable(const T& v) {
  using U = std::remove_cvref_t<T>;
  if constexpr (std::is_pointer_v<U>) {
    return v;
  } else if constexpr (requires { requires std::is_pointer_v<decltype(v.get())>; }) {
    return v.get();  // RefPtr<T>, WrapperRef<T>, Ref<T>, Ptr<T>
  } else if constexpr (std::is_base_of_v<ScriptWrappable, U>) {
    return const_cast<U*>(&v);
  } else if constexpr (requires { v.has_value(); *v; }) {
    return v.has_value() ? asWrappable(*v) : nullptr;
  } else {
    static_assert(kDependentFalse<U>, "interface IDL result: the C++ result is not a wrappable");
    return nullptr;
  }
}
// js::toJS (a realm's global ScriptWrappable converts to the realm's global object, js.md section 2).
template <class T>
JSValue wrappableToJS(js::Realm& realm, const T& v) {
  return js::toJS(realm, const_cast<ScriptWrappable*>(static_cast<const ScriptWrappable*>(asWrappable(v))));
}

template <class T>
JSValue promiseToJS(js::Realm& realm, const T& v) {
  using U = std::remove_cvref_t<T>;
  JSContext* ctx = js::context(realm);
  if constexpr (std::is_same_v<U, js::ScriptValue>) {
    return js::toJS(ctx, v);
  } else if constexpr (std::is_same_v<U, RefPtr<js::ScriptPromiseResolver>>) {
    return v ? js::toJS(ctx, v->promise()) : JS_UNDEFINED;
  } else {
    Promise* p = static_cast<Promise*>(asWrappable(v));
    if (!p) {  // a null promise result resolves with undefined
      RefPtr<Promise> resolved = Promise::resolved(PromiseValue());
      return js::toJSPromise(realm, *resolved);
    }
    return js::toJSPromise(realm, *p);
  }
}

// The generic C++-type-driven conversion (union alternatives, iterable pairs, records, sequences of
// unions): bool, numbers, strings, wrappables, script values, promises, enums, dictionaries, bytes,
// vectors, optionals and variants.
template <class T>
JSValue valueToJS(JSContext* ctx, js::Realm& realm, const T& v);

template <class T, class F>
JSValue sequenceToJS(JSContext* ctx, const T& seq, F&& element, bool frozen) {
  if constexpr (requires { seq.has_value(); *seq; }) {
    if (!seq.has_value()) return JS_NULL;
    return sequenceToJS(ctx, *seq, element, frozen);
  } else {
    JSValue array = JS_NewArray(ctx);
    if (JS_IsException(array)) return array;
    uint32_t i = 0;
    for (const auto& e : seq) {
      JSValue item = element(e);
      if (JS_IsException(item)) {
        JS_FreeValue(ctx, array);
        return item;
      }
      JS_SetPropertyUint32(ctx, array, i++, item);
    }
    if (frozen) JS_FreezeObject(ctx, array);  // FrozenArray<T> (WebIDL §3.2.30)
    return array;
  }
}

template <class T, class F>
JSValue recordToJS(JSContext* ctx, const T& record, F&& value) {
  if constexpr (requires { record.has_value(); *record; }) {
    if (!record.has_value()) return JS_NULL;
    return recordToJS(ctx, *record, value);
  } else {
    JSValue object = JS_NewObject(ctx);
    for (const auto& [k, v] : record) {
      JSValue item = value(v);
      if (JS_IsException(item)) {
        JS_FreeValue(ctx, object);
        return item;
      }
      JSValue key = stringToJS(ctx, k, false);
      JSAtom atom = JS_ValueToAtom(ctx, key);
      JS_FreeValue(ctx, key);
      JS_DefinePropertyValue(ctx, object, atom, item, JS_PROP_C_W_E);
      JS_FreeAtom(ctx, atom);
    }
    return object;
  }
}

template <class T>
JSValue enumToJS(JSContext* ctx, const T& v) {
  using U = std::remove_cvref_t<T>;
  if constexpr (std::is_enum_v<U>) {
    return EnumTraits<U>::toJS(ctx, v);
  } else if constexpr (requires { v.has_value(); *v; }) {
    return v.has_value() ? enumToJS(ctx, *v) : JS_NULL;
  } else {
    return stringToJS(ctx, v, true);  // a module that keeps the value as a string
  }
}

template <class T>
JSValue dictionaryToJS(JSContext* ctx, js::Realm& realm, const T& v) {
  using U = std::remove_cvref_t<T>;
  if constexpr (requires { v.has_value(); *v; }) {
    return v.has_value() ? dictionaryToJS(ctx, realm, *v) : JS_NULL;
  } else if constexpr (std::is_same_v<U, js::ScriptValue>) {
    return js::toJS(ctx, v);
  } else {
    return DictionaryTraits<U>::toJS(ctx, realm, v);
  }
}

template <class T>
JSValue valueToJS(JSContext* ctx, js::Realm& realm, const T& v) {
  using U = std::remove_cvref_t<T>;
  if constexpr (std::is_same_v<U, std::monostate> || std::is_same_v<U, std::nullopt_t>) {
    return JS_UNDEFINED;
  } else if constexpr (std::is_same_v<U, bool> || std::is_arithmetic_v<U>) {
    return numberToJS(ctx, v);
  } else if constexpr (std::is_enum_v<U>) {
    if constexpr (requires { EnumTraits<U>::toJS(ctx, v); }) return EnumTraits<U>::toJS(ctx, v);
    else return numberToJS(ctx, v);
  } else if constexpr (std::is_same_v<U, String> || std::is_same_v<U, AtomicString> || std::is_same_v<U, OptString>) {
    return stringToJS(ctx, v, true);
  } else if constexpr (std::is_same_v<U, js::ScriptValue>) {
    return js::toJS(ctx, v);
  } else if constexpr (std::is_same_v<U, Bytes>) {
    return js::toJSBytes(ctx, ByteSpan(v.data(), v.size()));
  } else if constexpr (std::is_same_v<U, RefPtr<Promise>>) {
    return promiseToJS(realm, v);
  } else if constexpr (requires { DictionaryTraits<U>::toJS(ctx, realm, v); }) {
    return DictionaryTraits<U>::toJS(ctx, realm, v);
  } else if constexpr (requires { std::visit([](const auto&) {}, v); } && requires { v.index(); }) {
    return std::visit([&](const auto& alt) { return valueToJS(ctx, realm, alt); }, v);
  } else if constexpr (requires { v.has_value(); *v; }) {
    return v.has_value() ? valueToJS(ctx, realm, *v) : JS_NULL;
  } else if constexpr (requires { v.first; v.second; }) {
    JSValue array = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, array, 0, valueToJS(ctx, realm, v.first));
    JS_SetPropertyUint32(ctx, array, 1, valueToJS(ctx, realm, v.second));
    return array;
  } else if constexpr (requires { v.begin(); v.end(); v.size(); }) {
    return sequenceToJS(ctx, v, [&](const auto& e) { return valueToJS(ctx, realm, e); }, false);
  } else {
    return wrappableToJS(realm, v);
  }
}

// --- operations ------------------------------------------------------------------------------------------

// Records the result of an operation call: the JS value, or an exception (recorded in `es`).
// Promise-returning operations never throw (WebIDL §3.6.9): `rejectOnException` turns a set `es` into a
// rejected promise.
inline JSValue finish(JSContext* ctx, ExceptionState& es, JSValue result, bool rejectOnException) {
  if (!es.hadException()) return result;
  JS_FreeValue(ctx, result);
  if (rejectOnException) return js::rejectedPromiseFromException(ctx, es);
  return js::throwException(ctx, es);
}
inline JSValue fail(JSContext* ctx, ExceptionState& es, bool rejectOnException) {
  if (rejectOnException) return js::rejectedPromiseFromException(ctx, es);
  return js::throwException(ctx, es);
}

// [Replaceable] setter (WebIDL §3.7.6.1): defines an own data property on the object.
JSValue replaceableSetter(JSContext* ctx, JSValueConst thisValue, const char* name, JSValueConst value);
// [PutForwards=attr] setter: Set(Get(this, name), attr, V) (§3.7.6.1 step 6.4).
JSValue putForwards(JSContext* ctx, JSValueConst thisValue, const char* name, const char* forwardTo, JSValueConst value);
// [Unscopable] (§3.7.3): prototype[@@unscopables] = a null-prototype object whose `names` are true.
void defineUnscopables(JSContext* ctx, JSValueConst prototype, const char* const* names, int count);
void defineSymbolFunction(JSContext* ctx, JSValueConst object, const char* symbol, const char* name, JSCFunction* fn,
                          int length);
// Installs one static function-list entry (lazily materialised by QuickJS), so members whose C++ is
// missing in a lenient manifest are simply not installed.
inline void install(JSContext* ctx, JSValueConst object, const JSCFunctionListEntry& entry) {
  JS_SetPropertyFunctionList(ctx, object, &entry, 1);
}

// [LegacyUnforgeable] (WebIDL §3.7.6, §3.8 "internally create a new object implementing the interface"): the
// unforgeable members are defined once per realm on a null-prototype template object by `install`, and their
// property descriptors are copied onto every new instance, so all instances of a realm share the accessor
// and operation function objects (as Chrome's instance templates do). `key` is unique per interface.
void installUnforgeableCached(js::Realm& realm, JSValueConst instance, const void* key,
                              void (*install)(js::Realm&, JSValue));

// --- interface objects (WebIDL §3.7.1-§3.7.2, §3.13) ---------------------------------------------------

// Forgets the interface objects recorded for a previous realm at the same address (registry installAll).
void beginRealm(js::Realm& realm);
// Creates the interface object of `type`: a constructor function whose [[Prototype]] is the parent
// interface's object (or %Function.prototype%), with `prototype` (non-writable, non-enumerable,
// non-configurable) and prototype.constructor. `call` handles both [[Call]] (this = undefined: TypeError)
// and [[Construct]] (this = NewTarget). Returns a new reference and records it for interfaceObject().
JSValue createInterfaceObject(js::Realm& realm, const js::WrapperTypeInfo& type, const char* name, int length,
                              JSCFunction* call);
// The interface object recorded for `type` in `realm`, or JS_UNDEFINED (not a new reference).
JSValueConst interfaceObject(js::Realm& realm, const js::WrapperTypeInfo* type);
// Defines a global (or namespace) property: { writable, non-enumerable, configurable } (§3.7.1).
void defineHidden(JSContext* ctx, JSValueConst object, const char* name, JSValue value);
// [LegacyNamespace]: the namespace object `ns` on the global (created by its namespace installer).
JSValue namespaceObject(js::Realm& realm, const char* ns);
// A namespace object (§3.13.1): an ordinary object with @@toStringTag, defined on the global.
JSValue createNamespaceObject(js::Realm& realm, const char* name);
// [LegacyFactoryFunction] (§3.7.2): a constructor named `name` whose `prototype` is the interface
// prototype object of `type`.
JSValue createFactoryFunction(js::Realm& realm, const js::WrapperTypeInfo& type, const char* name, int length,
                              JSCFunction* call);
// The constructor-call error for [[Call]] without new.
JSValue throwConstructWithoutNew(JSContext* ctx, const char* interfaceName);
JSValue throwIllegalConstructor(JSContext* ctx);
// GetPrototypeFromConstructor(newTarget, default) (ECMA-262 §10.1.14; WebIDL §3.7.1 step 1.3): the
// prototype for an object constructed with `newTarget`. New reference, or JS_EXCEPTION.
JSValue prototypeFromNewTarget(JSContext* ctx, JSValueConst newTarget, const js::WrapperTypeInfo& type);
// Wraps a newly constructed object with the prototype of NewTarget (subclassing).
template <class T>
JSValue constructed(JSContext* ctx, JSValueConst newTarget, const js::WrapperTypeInfo& type, const T& object) {
  ScriptWrappable* native = asWrappable(object);
  if (!native) return JS_ThrowTypeError(ctx, "Failed to construct '%s'", type.interfaceName);
  JSValue proto = prototypeFromNewTarget(ctx, newTarget, type);
  if (JS_IsException(proto)) return proto;
  JSValue wrapper = js::toJSWithPrototype(currentRealm(ctx), *native, proto);
  JS_FreeValue(ctx, proto);
  return wrapper;
}

// --- event handler IDL attributes (HTML §8.1.8.1) ---------------------------------------------------------

// The JS value of an event handler (its callable, or null).
JSValue eventHandlerToJS(JSContext* ctx, dom::EventListener* listener);
template <class T>
JSValue eventHandlerResultToJS(JSContext* ctx, const T& v) {
  if constexpr (requires { v.get(); }) return eventHandlerToJS(ctx, v.get());
  else return eventHandlerToJS(ctx, v);
}
// The listener for `value` ([LegacyTreatNonObjectAsNull]: non-objects clear the handler).
RefPtr<dom::EventListener> toEventHandler(JSContext* ctx, JSValueConst value, js::JSEventHandler::Kind kind);

// --- dictionaries (WebIDL §3.2.17; js.md §6 field forms) ------------------------------------------------------

template <class T>
inline constexpr bool kIsOptional = false;
template <class T>
inline constexpr bool kIsOptional<std::optional<T>> = true;

// Stores a converted member value into a struct field of any of the js.md §6 forms: plain T, std::optional<T>,
// or a nullable representation (a null String / RefPtr for an empty optional).
template <class F, class V>
void assign(F& field, V&& value) {
  using U = std::remove_cvref_t<V>;
  if constexpr (std::is_same_v<U, std::nullopt_t>) {
    field = F();
  } else if constexpr (std::is_assignable_v<F&, V&&>) {
    field = std::forward<V>(value);
  } else if constexpr (kIsOptional<U>) {
    if (value.has_value()) assign(field, std::move(*value));
    else field = F();
  } else if constexpr (kIsOptional<F>) {
    field = typename F::value_type(std::forward<V>(value));
  } else {
    field = F(std::forward<V>(value));
  }
}
// Whether a field holds a member value: an engaged optional, or, for members whose type is not nullable and
// that have no default, a non-null pointer-like value.
template <class F>
bool present(const F& field, bool alwaysPresent) {
  if constexpr (kIsOptional<F>) return field.has_value();
  else if constexpr (requires { static_cast<bool>(field.get()); }) return alwaysPresent || field.get() != nullptr;
  else return true;
}
template <class F>
const auto& fieldValue(const F& field) {
  if constexpr (kIsOptional<F>) return *field;
  else return field;
}

// A named or indexed getter result that means "not a supported property" (WebIDL §3.9: the getter returns
// null for names and indices outside the supported set).
template <class T>
bool isNullResult(const T& v) {
  using U = std::remove_cvref_t<T>;
  if constexpr (std::is_pointer_v<U>) return v == nullptr;
  else if constexpr (kIsOptional<U>) return !v.has_value();
  else if constexpr (requires { v.isNull(); }) return v.isNull();
  else if constexpr (requires { v.get(); }) return v.get() == nullptr;
  else return false;
}
template <class V>
std::vector<AtomicString> toAtomicStrings(const V& names) {
  std::vector<AtomicString> out;
  out.reserve(names.size());
  for (const auto& n : names) out.emplace_back(n);
  return out;
}

// [Serializable] in a lenient manifest: the class's serializableOps(), or null while it has none.
template <class T>
const js::SerializableOps* serializableOpsOf() {
  if constexpr (requires { T::serializableOps(); }) return &T::serializableOps();
  else return nullptr;
}

// For partials and namespaces whose members are free functions only.
struct NoClass {};

// WebIDL section 3.7.9: @@iterator = %Array.prototype.values% on the prototype of an indexed-getter interface without iterable<>.
void installArrayIterator(js::Realm& realm, JSValueConst proto);

// --- [Reflect] (HTML §2.6.1 "reflecting content attributes in IDL attributes") -------------------------------

// The integer parsing rules of HTML §2.3.4.1 (signed) / §2.3.4.2 (non-negative); nullopt on an error.
std::optional<int64_t> parseHTMLInteger(const String& s);
std::optional<double> parseHTMLFloat(const String& s);  // §2.3.4.4 "rules for parsing floating-point number values"

template <class T>
auto reflectGet(T& self, const char* attr, const char* kind) {
  AtomicString name(attr);
  const AtomicString& value = self.getAttribute(name);
  struct Result {
    const AtomicString* value;
    const char* kind;
    operator String() const {
      if (std::string_view(kind) == "nullableString") return value->isNull() ? String() : value->string();
      return value->isNull() ? String("") : value->string();
    }
    operator bool() const { return !value->isNull(); }
    operator int32_t() const {
      auto v = value->isNull() ? std::nullopt : parseHTMLInteger(value->string());
      return v && *v >= INT32_MIN && *v <= INT32_MAX ? static_cast<int32_t>(*v) : 0;
    }
    operator uint32_t() const {
      auto v = value->isNull() ? std::nullopt : parseHTMLInteger(value->string());
      return v && *v >= 0 && *v <= 2147483647 ? static_cast<uint32_t>(*v) : 0;
    }
    operator double() const {
      auto v = value->isNull() ? std::nullopt : parseHTMLFloat(value->string());
      return v ? *v : 0.0;
    }
  };
  return Result{&value, kind};
}
template <class T, class V>
void reflectSet(T& self, const char* attr, const char* kind, const V& value, ExceptionState& es) {
  AtomicString name(attr);
  std::string_view k(kind);
  if constexpr (std::is_same_v<std::remove_cvref_t<V>, bool>) {
    if (value) self.setAttribute(name, AtomicString(""), es);
    else self.removeAttribute(name);
  } else if constexpr (std::is_arithmetic_v<std::remove_cvref_t<V>>) {
    if (k == "unsigned" && static_cast<int64_t>(value) > 2147483647) {
      self.setAttribute(name, AtomicString(String::number(0)), es);  // §2.6.1: out of range sets the default
    } else {
      self.setAttribute(name, AtomicString(String::number(static_cast<double>(value))), es);
    }
  } else if constexpr (std::is_same_v<std::remove_cvref_t<V>, OptString>) {
    if (value.isNull()) self.removeAttribute(name);
    else self.setAttribute(name, AtomicString(value.get()), es);
  } else {
    self.setAttribute(name, AtomicString(String(value)), es);
  }
}

// [ReflectDefault], [ReflectRange], [ReflectPositive] and [ReflectPositiveWithFallback] (HTML §2.6.1 "reflecting content
// attributes in IDL attributes", numeric types). `def` is the value an absent or unparsable attribute reads as; `lo`/`hi` bound
// the value (Chrome clamps what the spec returns the default for: td.colSpan = 2000 reads 1000); modes PositiveWithFallback and Positive: zero (for
// floating-point values anything not above zero) reads as `def`, and setting zero stores `def`.
struct ReflectSpec {
  enum Mode : uint8_t { Plain, PositiveWithFallback, Positive };
  double def = 0;
  double lo = -2147483648.0;
  double hi = 2147483647.0;
  Mode mode = Plain;
};

template <class R, class T>
R reflectGetNumber(T& self, const char* attr, const ReflectSpec& spec, bool isFloat) {
  AtomicString name(attr);
  const AtomicString& value = self.getAttribute(name);
  double v = spec.def;
  if (!value.isNull()) {
    if (isFloat) {
      if (auto f = parseHTMLFloat(value.string()); f && (spec.mode == ReflectSpec::Plain || *f > 0)) v = *f;
    } else if (auto i = parseHTMLInteger(value.string())) {
      v = static_cast<double>(*i);
      if (spec.mode != ReflectSpec::Plain && v <= 0) v = spec.def;
      else if (v < spec.lo) v = spec.lo;
      else if (v > spec.hi) v = spec.hi;
    }
  }
  return static_cast<R>(v);
}
template <class T>
void reflectSetNumber(T& self, const char* attr, double value, const ReflectSpec& spec, bool isFloat, ExceptionState& es) {
  AtomicString name(attr);
  if (isFloat) {
    if (spec.mode != ReflectSpec::Plain && !(value > 0)) return;  // §2.6.1: non-positive values are ignored
  } else if (spec.mode == ReflectSpec::PositiveWithFallback && value == 0) {
    value = spec.def;  // §2.6.1 positive-with-fallback: zero stores the default (Chrome does not throw here)
  } else if (value > spec.hi && spec.hi >= 2147483647.0) {
    value = spec.def;  // out of the unsigned long range for the content attribute: the default
  } else if (value > spec.hi) {
    value = spec.hi;
  } else if (value < spec.lo) {
    value = spec.lo;
  }
  self.setAttribute(name, AtomicString(String::number(value)), es);
}
// Element? reflection (HTML §2.6.2 "reflecting content attributes in IDL attributes of element reference type"): the
// explicitly set element, else the element the attribute's ID names (html/elements/sections/aria_reflection.h).
dom::Element* reflectedElement(dom::Element& host, const char* attribute);
void setReflectedElement(dom::Element& host, const char* attribute, dom::Element* value);

// --- [Default] toJSON (WebIDL §3.7.8) ---------------------------------------------------------------------

// Adds `value` (taken) as property `name` of the result object.
void addJSONProperty(JSContext* ctx, JSValueConst object, const char* name, JSValue value);

}  // namespace support
}  // namespace web::bindings
