// The JavaScript side of IndexedDB (idb_script.h). Owner: webapi-storage-idb.
#include "webapi/indexeddb/idb_script.h"

#include <cmath>

#include "dom/execution_context.h"
#include "webapi/indexeddb/indexeddb.h"

#if CPP_HTML_ENABLE_JS
#include "js/binding_support.h"
#include "js/quickjs_interop.h"
#include "js/state.h"
#include "js/wrapper.h"
#endif

namespace web::webapi::idb::script {

#if CPP_HTML_ENABLE_JS

js::Realm* realmFor(dom::ExecutionContext& context) {
  if (js::Realm* current = js::Realm::current()) return current;
  return js::Realm::forExecutionContext(context);
}

namespace {

void clearException(JSContext* ctx) { JS_FreeValue(ctx, JS_GetException(ctx)); }

// §2.8 "convert a value to a key", with the cycle check of "seen" (the arrays being converted) and the depth and size
// bounds that keep hostile nesting from exhausting the native stack.
class KeyConverter {
 public:
  explicit KeyConverter(JSContext* ctx) : ctx_(ctx) {}
  bool convert(JSValueConst v, Key& out, int depth) {
    if (depth > kMaxKeyDepth || ++nodes_ > kMaxKeyNodes) return false;
    if (JS_IsNumber(v)) {
      double d;
      if (JS_ToFloat64(ctx_, &d, v) < 0) {
        clearException(ctx_);
        return false;
      }
      if (std::isnan(d)) return false;
      out = Key::makeNumber(d);
      return true;
    }
    if (JS_IsString(v)) {
      std::optional<String> s = js::toStringValue(ctx_, v);
      if (!s) {
        clearException(ctx_);
        return false;
      }
      out = Key::makeString(*s);
      return true;
    }
    if (!JS_IsObject(v)) return false;
    if (JS_IsDate(v)) {
      double t;
      if (JS_ToFloat64(ctx_, &t, v) < 0) {
        clearException(ctx_);
        return false;
      }
      if (std::isnan(t)) return false;
      out = Key::makeDate(t);
      return true;
    }
    if (isBufferSource(v)) {
      if (JS_IsArrayBuffer(v)) {  // a detached ArrayBuffer is not a key (§2.8); views are checked by toBytes
        size_t size = 0;
        JS_GetArrayBuffer(ctx_, &size, v);
        if (JS_HasException(ctx_)) {
          clearException(ctx_);
          return false;
        }
      }
      ExceptionState es;
      Bytes bytes = js::toBytes(ctx_, v, es);
      if (es.hadException()) {  // a detached buffer
        clearException(ctx_);
        return false;
      }
      out = Key::makeBinary(std::move(bytes));
      return true;
    }
    if (JS_IsArray(v)) return convertArray(v, out, depth);
    return false;
  }

 private:
  bool isBufferSource(JSValueConst v) {
    if (JS_IsArrayBuffer(v) || JS_GetTypedArrayType(v) >= 0) return true;
    JSValue buffer = JS_UNDEFINED;
    double offset, length;
    if (js::dataViewSlots(ctx_, v, &buffer, &offset, &length)) {
      JS_FreeValue(ctx_, buffer);
      return true;
    }
    clearException(ctx_);
    return false;
  }
  bool convertArray(JSValueConst v, Key& out, int depth) {
    for (const void* seen : seen_)
      if (seen == JS_VALUE_GET_PTR(v)) return false;  // a cycle
    JSValue lengthValue = JS_GetPropertyStr(ctx_, v, "length");
    uint32_t length = 0;
    int rc = JS_ToUint32(ctx_, &length, lengthValue);
    JS_FreeValue(ctx_, lengthValue);
    if (rc < 0) {
      clearException(ctx_);
      return false;
    }
    seen_.push_back(JS_VALUE_GET_PTR(v));
    std::vector<Key> items;
    bool ok = true;
    for (uint32_t i = 0; i < length && ok; ++i) {
      JSAtom atom = JS_NewAtomUInt32(ctx_, i);
      JSPropertyDescriptor desc;
      int own = JS_GetOwnProperty(ctx_, &desc, v, atom);
      JS_FreeAtom(ctx_, atom);
      if (own <= 0) {  // a hole (§2.8 step: HasOwnProperty false returns invalid)
        if (own < 0) clearException(ctx_);
        ok = false;
        break;
      }
      JS_FreeValue(ctx_, desc.value);
      JS_FreeValue(ctx_, desc.getter);
      JS_FreeValue(ctx_, desc.setter);
      JSValue element = JS_GetPropertyUint32(ctx_, v, i);
      if (JS_IsException(element)) {
        clearException(ctx_);
        ok = false;
        break;
      }
      Key key;
      ok = convert(element, key, depth + 1);
      JS_FreeValue(ctx_, element);
      if (ok) items.push_back(std::move(key));
    }
    seen_.pop_back();
    if (!ok) return false;
    out = Key::makeArray(std::move(items));
    return true;
  }
  JSContext* ctx_;
  size_t nodes_ = 0;
  std::vector<const void*> seen_;
};

JSValue keyToJS(JSContext* ctx, const Key& key, int depth) {
  switch (key.type) {
    case Key::Type::Number:
      return JS_NewFloat64(ctx, key.number);
    case Key::Type::Date:
      return JS_NewDate(ctx, key.number);
    case Key::Type::String:
      return js::newString(ctx, key.string);
    case Key::Type::Binary:
      return JS_NewArrayBufferCopy(ctx, key.binary.data(), key.binary.size());
    case Key::Type::Array: {
      JSValue array = JS_NewArray(ctx);
      if (depth > kMaxKeyDepth) return array;
      for (uint32_t i = 0; i < key.array.size(); ++i) JS_SetPropertyUint32(ctx, array, i, keyToJS(ctx, key.array[i], depth + 1));
      return array;
    }
    default:
      return JS_UNDEFINED;
  }
}

// Whether `v` is a Blob (or File) platform object.
bool isBlobKind(JSValueConst v, bool& isFile) {
  js::WrapperData* data = js::wrapperDataOf(v);
  if (!data || !data->type) return false;
  const js::WrapperTypeInfo* blob = js::wrapperTypeInfoByName("Blob");
  const js::WrapperTypeInfo* file = js::wrapperTypeInfoByName("File");
  isFile = file && js::inheritsFrom(data->type, file);
  return blob && js::inheritsFrom(data->type, blob);
}

// §2.10 "evaluate a key path on a value": nullopt is failure. The identifiers are looked up as own properties
// (inherited ones fail), except `length` of a string and the Blob and File attributes.
std::optional<JSValue> evaluatePath(JSContext* ctx, JSValueConst root, const std::vector<String>& parts) {
  JSValue current = JS_DupValue(ctx, root);
  for (const String& identifier : parts) {
    std::string name = identifier.toUtf8();
    JSValue next = JS_UNDEFINED;
    bool found = false;
    bool isFile = false;
    if (JS_IsString(current)) {
      if (name == "length") {
        next = JS_GetPropertyStr(ctx, current, "length");
        found = true;
      }
    } else if (JS_IsObject(current)) {
      if (isBlobKind(current, isFile) && (name == "size" || name == "type" || (isFile && (name == "name" || name == "lastModified")))) {
        next = JS_GetPropertyStr(ctx, current, name.c_str());
        found = true;
      } else {
        JSAtom atom = JS_NewAtomLen(ctx, name.data(), name.size());
        JSPropertyDescriptor desc;
        int own = JS_GetOwnProperty(ctx, &desc, current, atom);
        if (own > 0) {
          JS_FreeValue(ctx, desc.value);
          JS_FreeValue(ctx, desc.getter);
          JS_FreeValue(ctx, desc.setter);
          next = JS_GetProperty(ctx, current, atom);
          found = true;
        } else if (own < 0) {
          clearException(ctx);
        }
        JS_FreeAtom(ctx, atom);
      }
    }
    JS_FreeValue(ctx, current);
    if (!found || JS_IsException(next)) {
      if (found) clearException(ctx);
      return std::nullopt;
    }
    current = next;
  }
  return current;
}

}  // namespace

std::optional<Key> toKey(js::Realm& realm, const js::ScriptValue& value) {
  JSContext* ctx = js::context(realm);
  Key key;
  if (!KeyConverter(ctx).convert(js::raw(value), key, 0)) return std::nullopt;
  return key;
}

std::vector<Key> toMultiEntryKeys(js::Realm& realm, const js::ScriptValue& value, bool& valid) {
  JSContext* ctx = js::context(realm);
  std::vector<Key> keys;
  valid = true;
  JSValueConst v = js::raw(value);
  if (JS_IsObject(v) && JS_IsArray(v)) {
    JSValue lengthValue = JS_GetPropertyStr(ctx, v, "length");
    uint32_t length = 0;
    int rc = JS_ToUint32(ctx, &length, lengthValue);
    JS_FreeValue(ctx, lengthValue);
    if (rc < 0) {
      clearException(ctx);
      valid = false;
      return keys;
    }
    for (uint32_t i = 0; i < length && i < kMaxKeyNodes; ++i) {  // §2.8: members that are not valid keys are skipped
      JSValue element = JS_GetPropertyUint32(ctx, v, i);
      if (JS_IsException(element)) {
        clearException(ctx);
        continue;
      }
      Key key;
      if (KeyConverter(ctx).convert(element, key, 0)) {
        bool dup = false;
        for (const Key& k : keys)
          if (compare(k, key) == 0) dup = true;
        if (!dup) keys.push_back(std::move(key));
      }
      JS_FreeValue(ctx, element);
    }
    return keys;
  }
  Key key;
  if (KeyConverter(ctx).convert(v, key, 0)) keys.push_back(std::move(key));
  else valid = false;
  return keys;
}

js::ScriptValue fromKey(js::Realm& realm, const Key& key) {
  JSContext* ctx = js::context(realm);
  return js::adopt(ctx, keyToJS(ctx, key, 0));
}

js::ScriptValue fromKeyPath(js::Realm& realm, const KeyPath& path) {
  JSContext* ctx = js::context(realm);
  switch (path.kind) {
    case KeyPath::Kind::Null:
      return js::ScriptValue::null();
    case KeyPath::Kind::String:
      return js::adopt(ctx, js::newString(ctx, path.string));
    case KeyPath::Kind::Array: {
      JSValue array = JS_NewArray(ctx);
      for (uint32_t i = 0; i < path.array.size(); ++i) JS_SetPropertyUint32(ctx, array, i, js::newString(ctx, path.array[i]));
      return js::adopt(ctx, array);
    }
  }
  return js::ScriptValue::null();
}

// §2.10 "extract a key from a value using a key path".
Extracted extractKey(js::Realm& realm, const js::ScriptValue& value, const KeyPath& path) {
  JSContext* ctx = js::context(realm);
  Extracted result;
  auto one = [&](const String& p, Key& key) -> Extracted::Status {
    std::optional<JSValue> evaluated = evaluatePath(ctx, js::raw(value), splitKeyPath(p));
    if (!evaluated) return Extracted::Status::Failure;
    bool ok = KeyConverter(ctx).convert(*evaluated, key, 0);
    JS_FreeValue(ctx, *evaluated);
    return ok ? Extracted::Status::Ok : Extracted::Status::Invalid;
  };
  if (path.kind == KeyPath::Kind::String) {
    result.status = one(path.string, result.key);
  } else if (path.kind == KeyPath::Kind::Array) {
    std::vector<Key> keys;
    result.status = Extracted::Status::Ok;
    for (const String& p : path.array) {
      Key key;
      Extracted::Status s = one(p, key);
      if (s == Extracted::Status::Failure) {  // any failure wins over an invalid key
        result.status = s;
        break;
      }
      if (s == Extracted::Status::Invalid) result.status = s;
      keys.push_back(std::move(key));
    }
    if (result.status == Extracted::Status::Ok) result.key = Key::makeArray(std::move(keys));
  }
  return result;
}

std::optional<js::ScriptValue> evaluateKeyPath(js::Realm& realm, const js::ScriptValue& value, const String& path) {
  JSContext* ctx = js::context(realm);
  std::optional<JSValue> evaluated = evaluatePath(ctx, js::raw(value), splitKeyPath(path));
  if (!evaluated) return std::nullopt;
  return js::adopt(ctx, *evaluated);
}

bool isGetAllOptions(js::Realm& realm, const js::ScriptValue& value) {
  JSContext* ctx = js::context(realm);
  JSValueConst v = js::raw(value);
  if (!JS_IsObject(v)) return false;
  if (JS_IsDate(v) || JS_IsArray(v) || JS_IsArrayBuffer(v) || JS_GetTypedArrayType(v) >= 0) return false;
  ExceptionState probe;
  if (const auto* info = static_cast<const js::WrapperTypeInfo*>(IDBKeyRange::kWrapperTypeKey.info))
    if (js::unwrapChecked(ctx, v, info, "IDBKeyRange", probe)) return false;
  return !toKey(realm, value).has_value();
}

bool readGetAllOptions(js::Realm& realm, const js::ScriptValue& value, GetAllOptions& out, ExceptionState& es) {
  JSContext* ctx = js::context(realm);
  JSValueConst v = js::raw(value);
  // WebIDL §3.2.17 converts the members in lexicographic order: count, direction, query.
  JSValue count = JS_GetPropertyStr(ctx, v, "count");
  if (JS_IsException(count)) {
    es.rethrowJSException();
    return false;
  }
  if (!JS_IsUndefined(count)) {
    double d;
    int rc = JS_ToFloat64(ctx, &d, count);
    JS_FreeValue(ctx, count);
    if (rc < 0) {
      es.rethrowJSException();
      return false;
    }
    if (std::isnan(d) || std::isinf(d) || std::trunc(d) < 0 || std::trunc(d) > 4294967295.0) {
      es.throwTypeError("Failed to read the 'count' property from 'IDBGetAllOptions': Value is outside the 'unsigned long' value range.");
      return false;
    }
    out.count = static_cast<uint32_t>(std::trunc(d));
  } else {
    JS_FreeValue(ctx, count);
  }
  JSValue direction = JS_GetPropertyStr(ctx, v, "direction");
  if (JS_IsException(direction)) {
    es.rethrowJSException();
    return false;
  }
  if (!JS_IsUndefined(direction)) {
    std::optional<String> s = js::toStringValue(ctx, direction);
    JS_FreeValue(ctx, direction);
    if (!s) {
      es.rethrowJSException();
      return false;
    }
    out.direction = s->toUtf8();
  } else {
    JS_FreeValue(ctx, direction);
  }
  JSValue query = JS_GetPropertyStr(ctx, v, "query");
  if (JS_IsException(query)) {
    es.rethrowJSException();
    return false;
  }
  out.query = JS_IsUndefined(query) ? js::ScriptValue::null() : js::adopt(ctx, query);
  return true;
}

// §2.10 "check that a key could be injected into a value".
bool canInjectKey(js::Realm& realm, const js::ScriptValue& value, const String& path) {
  JSContext* ctx = js::context(realm);
  std::vector<String> parts = splitKeyPath(path);
  if (parts.empty()) return false;
  JSValue current = JS_DupValue(ctx, js::raw(value));
  bool ok = true;
  for (size_t i = 0; i + 1 < parts.size() && ok; ++i) {
    if (!JS_IsObject(current)) {
      ok = false;
      break;
    }
    std::string name = parts[i].toUtf8();
    JSAtom atom = JS_NewAtomLen(ctx, name.data(), name.size());
    JSPropertyDescriptor desc;
    int own = JS_GetOwnProperty(ctx, &desc, current, atom);
    if (own > 0) {
      JS_FreeValue(ctx, desc.value);
      JS_FreeValue(ctx, desc.getter);
      JS_FreeValue(ctx, desc.setter);
      JSValue next = JS_GetProperty(ctx, current, atom);
      JS_FreeValue(ctx, current);
      current = next;
      if (JS_IsException(current)) {
        clearException(ctx);
        current = JS_UNDEFINED;
        ok = false;
      }
    } else {
      if (own < 0) clearException(ctx);
      JS_FreeAtom(ctx, atom);
      JS_FreeValue(ctx, current);
      return true;  // the remaining members will be created
    }
    JS_FreeAtom(ctx, atom);
  }
  if (ok && !JS_IsObject(current)) ok = false;
  JS_FreeValue(ctx, current);
  return ok;
}

// §2.10 "inject a key into a value using a key path".
bool injectKey(js::Realm& realm, const js::ScriptValue& value, const String& path, const Key& key) {
  JSContext* ctx = js::context(realm);
  std::vector<String> parts = splitKeyPath(path);
  if (parts.empty()) return false;
  JSValue current = JS_DupValue(ctx, js::raw(value));
  for (size_t i = 0; i < parts.size(); ++i) {
    if (!JS_IsObject(current)) {
      JS_FreeValue(ctx, current);
      return false;
    }
    std::string name = parts[i].toUtf8();
    JSAtom atom = JS_NewAtomLen(ctx, name.data(), name.size());
    if (i + 1 == parts.size()) {
      int rc = JS_DefinePropertyValue(ctx, current, atom, keyToJS(ctx, key, 0), JS_PROP_C_W_E);
      JS_FreeAtom(ctx, atom);
      JS_FreeValue(ctx, current);
      if (rc < 0) clearException(ctx);
      return rc >= 0;
    }
    JSPropertyDescriptor desc;
    int own = JS_GetOwnProperty(ctx, &desc, current, atom);
    JSValue next = JS_UNDEFINED;
    if (own > 0) {
      JS_FreeValue(ctx, desc.value);
      JS_FreeValue(ctx, desc.getter);
      JS_FreeValue(ctx, desc.setter);
      next = JS_GetProperty(ctx, current, atom);
    } else {
      if (own < 0) clearException(ctx);
      next = JS_NewObject(ctx);
      JS_DefinePropertyValue(ctx, current, atom, JS_DupValue(ctx, next), JS_PROP_C_W_E);
    }
    JS_FreeAtom(ctx, atom);
    JS_FreeValue(ctx, current);
    if (JS_IsException(next)) {
      clearException(ctx);
      return false;
    }
    current = next;
  }
  JS_FreeValue(ctx, current);
  return false;
}

Value serialize(js::Realm& realm, const js::ScriptValue& value, ExceptionState& es) {
  return js::StructuredSerializer::serializeForStorage(realm, value, es);
}

js::ScriptValue deserialize(js::Realm& realm, const js::SerializedScriptValue& value) {
  ExceptionState es;
  js::ScriptValue v = js::StructuredSerializer::deserialize(realm, value, es);
  if (es.hadException()) {
    if (es.isJSException()) clearException(js::context(realm));
    return js::ScriptValue();
  }
  return v;
}

bool toKeyRange(js::Realm& realm, const js::ScriptValue& value, bool require, QueryRange& out, ExceptionState& es) {
  JSContext* ctx = js::context(realm);
  JSValueConst v = js::raw(value);
  out = QueryRange();
  if (JS_IsObject(v)) {
    ExceptionState probe;
    const auto* info = static_cast<const js::WrapperTypeInfo*>(IDBKeyRange::kWrapperTypeKey.info);
    if (info) {
      if (ScriptWrappable* object = js::unwrapChecked(ctx, v, info, "IDBKeyRange", probe)) {
        out.present = true;
        out.range = static_cast<IDBKeyRange*>(object)->range();
        return true;
      }
    }
  }
  if (value.isNullOrUndefined()) {
    if (!require) return true;
    es.throwDOMException(DOMExceptionCode::DataError, "No key or key range specified.");
    return false;
  }
  std::optional<Key> key = toKey(realm, value);
  if (!key) {
    es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
    return false;
  }
  out.present = true;
  out.range = KeyRange::only(std::move(*key));
  return true;
}

js::ScriptValue toScript(js::Realm& realm, const Result& result) {
  JSContext* ctx = js::context(realm);
  auto valueOf = [&](const Value& v) -> JSValue {
    if (!v) return JS_UNDEFINED;
    js::ScriptValue s = deserialize(realm, *v);
    return js::dupSlot(ctx, s.slot());
  };
  switch (result.kind) {
    case Result::Kind::Undefined:
    case Result::Kind::Cursor:
      return js::ScriptValue::undefined();
    case Result::Kind::Null:
      return js::ScriptValue::null();
    case Result::Kind::Key:
      return fromKey(realm, result.key);
    case Result::Kind::Value:
      return js::adopt(ctx, valueOf(result.value));
    case Result::Kind::Number:
      return js::adopt(ctx, JS_NewFloat64(ctx, result.number));
    case Result::Kind::Keys: {
      JSValue array = JS_NewArray(ctx);
      for (uint32_t i = 0; i < result.keys.size(); ++i) JS_SetPropertyUint32(ctx, array, i, keyToJS(ctx, result.keys[i], 0));
      return js::adopt(ctx, array);
    }
    case Result::Kind::Values: {
      JSValue array = JS_NewArray(ctx);
      for (uint32_t i = 0; i < result.values.size(); ++i) JS_SetPropertyUint32(ctx, array, i, valueOf(result.values[i]));
      return js::adopt(ctx, array);
    }
    case Result::Kind::Records: {
      JSValue array = JS_NewArray(ctx);
      for (uint32_t i = 0; i < result.records.size(); ++i) {
        const Result::Record& r = result.records[i];
        js::ScriptValue value = js::adopt(ctx, valueOf(r.value));
        RefPtr<IDBRecord> record = IDBRecord::create(fromKey(realm, r.key), fromKey(realm, r.primary), value);
        JS_SetPropertyUint32(ctx, array, i, js::toJS(realm, record.get()));
      }
      return js::adopt(ctx, array);
    }
  }
  return js::ScriptValue::undefined();
}

namespace {
// DOMStringList.prototype.item / contains over the frozen array they are installed on.
JSValue stringListItem(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  uint32_t index = 0;
  if (argc < 1 || JS_ToUint32(ctx, &index, argv[0]) < 0) return JS_ThrowTypeError(ctx, "Failed to execute 'item' on 'DOMStringList': 1 argument required, but only 0 present.");
  JSValue element = JS_GetPropertyUint32(ctx, thisVal, index);
  return JS_IsUndefined(element) ? JS_NULL : element;
}
JSValue stringListContains(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  if (argc < 1) return JS_ThrowTypeError(ctx, "Failed to execute 'contains' on 'DOMStringList': 1 argument required, but only 0 present.");
  std::optional<String> wanted = js::toStringValue(ctx, argv[0]);
  if (!wanted) return JS_EXCEPTION;
  JSValue lengthValue = JS_GetPropertyStr(ctx, thisVal, "length");
  uint32_t length = 0;
  JS_ToUint32(ctx, &length, lengthValue);
  JS_FreeValue(ctx, lengthValue);
  for (uint32_t i = 0; i < length; ++i) {
    JSValue element = JS_GetPropertyUint32(ctx, thisVal, i);
    std::optional<String> s = js::toStringValue(ctx, element);
    JS_FreeValue(ctx, element);
    if (s && *s == *wanted) return JS_TRUE;
  }
  return JS_FALSE;
}
}  // namespace

js::ScriptValue makeStringList(js::Realm& realm, const std::vector<String>& names) {
  JSContext* ctx = js::context(realm);
  JSValue array = JS_NewArray(ctx);
  for (uint32_t i = 0; i < names.size(); ++i) JS_SetPropertyUint32(ctx, array, i, js::newString(ctx, names[i]));
  JS_DefinePropertyValueStr(ctx, array, "item", JS_NewCFunction(ctx, stringListItem, "item", 1), JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
  JS_DefinePropertyValueStr(ctx, array, "contains", JS_NewCFunction(ctx, stringListContains, "contains", 1), JS_PROP_CONFIGURABLE | JS_PROP_WRITABLE);
  // instanceof DOMStringList, its @@toStringTag and @@iterator, through the interface's prototype object.
  JSValue constructor = JS_GetPropertyStr(ctx, js::global(realm), "DOMStringList");
  if (JS_IsObject(constructor)) {
    JSValue proto = JS_GetPropertyStr(ctx, constructor, "prototype");
    if (JS_IsObject(proto)) JS_SetPrototype(ctx, array, proto);
    JS_FreeValue(ctx, proto);
  }
  JS_FreeValue(ctx, constructor);
  JS_FreezeObject(ctx, array);
  return js::adopt(ctx, array);
}

#else  // JavaScript compiled out: no realm, every conversion fails early.

js::Realm* realmFor(dom::ExecutionContext&) { return nullptr; }
std::optional<Key> toKey(js::Realm&, const js::ScriptValue&) { return std::nullopt; }
std::vector<Key> toMultiEntryKeys(js::Realm&, const js::ScriptValue&, bool& valid) {
  valid = false;
  return {};
}
js::ScriptValue fromKey(js::Realm&, const Key&) { return js::ScriptValue(); }
js::ScriptValue fromKeyPath(js::Realm&, const KeyPath&) { return js::ScriptValue(); }
std::optional<js::ScriptValue> evaluateKeyPath(js::Realm&, const js::ScriptValue&, const String&) { return std::nullopt; }
bool isGetAllOptions(js::Realm&, const js::ScriptValue&) { return false; }
bool readGetAllOptions(js::Realm&, const js::ScriptValue&, GetAllOptions&, ExceptionState&) { return false; }
Extracted extractKey(js::Realm&, const js::ScriptValue&, const KeyPath&) { return {}; }
bool canInjectKey(js::Realm&, const js::ScriptValue&, const String&) { return false; }
bool injectKey(js::Realm&, const js::ScriptValue&, const String&, const Key&) { return false; }
Value serialize(js::Realm&, const js::ScriptValue&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::DataCloneError, "Scripting is disabled.");
  return nullptr;
}
js::ScriptValue deserialize(js::Realm&, const js::SerializedScriptValue&) { return js::ScriptValue(); }
bool toKeyRange(js::Realm&, const js::ScriptValue&, bool, QueryRange&, ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::DataError, "The parameter is not a valid key.");
  return false;
}
js::ScriptValue toScript(js::Realm&, const Result&) { return js::ScriptValue(); }
js::ScriptValue makeStringList(js::Realm&, const std::vector<String>&) { return js::ScriptValue(); }

#endif

}  // namespace web::webapi::idb::script
