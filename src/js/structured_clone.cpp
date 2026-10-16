// Structured serialization (docs/design/js.md §8, HTML §2.7). Owner after
// wave 0: js-runtime-gc.
//
// The byte format (little endian): one tag byte per value followed by its
// payload. The SerializedScriptValue container, writer and reader are
// JS-independent and compile in both modes; StructuredSerializer's JS entry
// points are JS-only (no_js.cpp has the inert variant). Wave 0 serializes
// primitives and primitive strings; objects (HTML §2.7.3 steps 6-26:
// wrappers of primitives, Date, RegExp, buffers, Map, Set, Array, plain
// objects, errors, platform objects) are js-runtime-gc's and throw
// DataCloneError until then.
#include "js/structured_clone.h"

#include <cstring>

#if CPP_HTML_ENABLE_JS
#include <cmath>

#include "js/quickjs_interop.h"
#include "js/realm.h"
#endif

namespace web::js {

// --- container ------------------------------------------------------------------------

RefPtr<SerializedScriptValue> SerializedScriptValue::create(Bytes data) {
  RefPtr<SerializedScriptValue> v = adoptRef(new SerializedScriptValue());
  v->data_ = std::move(data);
  return v;
}

namespace {
enum Tag : uint8_t { kUndefined = 0, kNull = 1, kFalse = 2, kTrue = 3, kNumber = 4, kString = 5 };
}

RefPtr<SerializedScriptValue> SerializedScriptValue::nullValue() { return create(Bytes{kNull}); }

// --- writer / reader -------------------------------------------------------------------

void SerializedWriter::writeUint32(uint32_t v) {
  for (int i = 0; i < 4; ++i) target_.mutableData().push_back(static_cast<uint8_t>(v >> (8 * i)));
}

void SerializedWriter::writeUint64(uint64_t v) {
  for (int i = 0; i < 8; ++i) target_.mutableData().push_back(static_cast<uint8_t>(v >> (8 * i)));
}

void SerializedWriter::writeDouble(double v) {
  uint64_t bits;
  std::memcpy(&bits, &v, sizeof bits);
  writeUint64(bits);
}

void SerializedWriter::writeString(const String& s) {
  writeUint32(static_cast<uint32_t>(s.length()));
  for (char16_t c : s.view()) {
    target_.mutableData().push_back(static_cast<uint8_t>(c));
    target_.mutableData().push_back(static_cast<uint8_t>(c >> 8));
  }
}

void SerializedWriter::writeBytes(ByteSpan bytes) {
  writeUint32(static_cast<uint32_t>(bytes.size()));
  target_.mutableData().insert(target_.mutableData().end(), bytes.begin(), bytes.end());
}

uint32_t SerializedWriter::addAttachment(RefPtr<ThreadSafeRefCountedBase> attachment) {
  target_.attachments().push_back(std::move(attachment));
  return static_cast<uint32_t>(target_.attachments().size() - 1);
}

uint32_t TransferWriter::addTransferred(RefPtr<ThreadSafeRefCountedBase> state) {
  target_.attachments().push_back(std::move(state));
  return static_cast<uint32_t>(target_.attachments().size() - 1);
}

// Every read is bounds-checked: serialized data may come from another agent.
bool SerializedReader::readUint32(uint32_t& v) {
  const Bytes& d = source_.data();
  if (pos_ > d.size() || d.size() - pos_ < 4) return false;
  v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(d[pos_ + i]) << (8 * i);
  pos_ += 4;
  return true;
}

bool SerializedReader::readUint64(uint64_t& v) {
  const Bytes& d = source_.data();
  if (pos_ > d.size() || d.size() - pos_ < 8) return false;
  v = 0;
  for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(d[pos_ + i]) << (8 * i);
  pos_ += 8;
  return true;
}

bool SerializedReader::readDouble(double& v) {
  uint64_t bits = 0;
  if (!readUint64(bits)) return false;
  std::memcpy(&v, &bits, sizeof v);
  return true;
}

bool SerializedReader::readString(String& s) {
  uint32_t length = 0;
  const Bytes& d = source_.data();
  if (!readUint32(length) || (d.size() - pos_) / 2 < length) return false;
  std::u16string units(length, u'\0');
  for (uint32_t i = 0; i < length; ++i) units[i] = static_cast<char16_t>(d[pos_ + 2 * i] | (d[pos_ + 2 * i + 1] << 8));
  pos_ += 2 * static_cast<size_t>(length);
  s = String(StringView(units));
  return true;
}

bool SerializedReader::readBytes(Bytes& bytes) {
  uint32_t length = 0;
  const Bytes& d = source_.data();
  if (!readUint32(length) || d.size() - pos_ < length) return false;
  bytes.assign(d.begin() + static_cast<std::ptrdiff_t>(pos_), d.begin() + static_cast<std::ptrdiff_t>(pos_ + length));
  pos_ += length;
  return true;
}

ThreadSafeRefCountedBase* SerializedReader::attachment(uint32_t index) const {
  const auto& a = source_.attachments();
  return index < a.size() ? a[index].get() : nullptr;
}

bool SerializedReader::readTag(uint8_t& tag) {
  const Bytes& d = source_.data();
  if (pos_ >= d.size()) return false;
  tag = d[pos_++];
  return true;
}

#if CPP_HTML_ENABLE_JS

// HTML §2.7.3 StructuredSerializeInternal, primitive steps 1-5.
RefPtr<SerializedScriptValue> StructuredSerializer::serialize(Realm& realm, const ScriptValue& value,
                                                              const std::vector<ScriptValue>& transfer,
                                                              ExceptionState& es) {
  RefPtr<SerializedScriptValue> out = SerializedScriptValue::create();
  if (!realm.isAlive()) return out;
  if (!transfer.empty()) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "Transferring objects is not supported yet.");
    return nullptr;
  }
  JSContext* ctx = context(realm);
  JSValueConst v = raw(value);
  SerializedWriter w(*out);
  Bytes& d = out->mutableData();
  if (JS_IsUndefined(v)) {
    d.push_back(kUndefined);
  } else if (JS_IsNull(v)) {
    d.push_back(kNull);
  } else if (JS_IsBool(v)) {
    d.push_back(JS_VALUE_GET_BOOL(v) ? kTrue : kFalse);
  } else if (JS_IsNumber(v)) {
    double x = 0;
    JS_ToFloat64(ctx, &x, v);
    d.push_back(kNumber);
    w.writeDouble(x);
  } else if (JS_IsString(v)) {
    std::optional<String> s = toStringValue(ctx, v);
    d.push_back(kString);
    w.writeString(s.value_or(String("")));
  } else {
    // Step 3: a Symbol, and in wave 0 every object and BigInt.
    es.throwDOMException(DOMExceptionCode::DataCloneError, "The value could not be cloned.");
    return nullptr;
  }
  return out;
}

// HTML §2.7.7 StructuredDeserialize, primitive steps.
ScriptValue StructuredSerializer::deserialize(Realm& realm, const SerializedScriptValue& value, ExceptionState& es) {
  if (!realm.isAlive()) return ScriptValue();
  JSContext* ctx = context(realm);
  SerializedReader r(value);
  uint8_t tag = 0;
  if (!r.readTag(tag)) return ScriptValue();  // empty data reads as undefined
  switch (tag) {
    case kUndefined: return ScriptValue();
    case kNull: return adopt(ctx, JS_NULL);
    case kFalse: return adopt(ctx, JS_FALSE);
    case kTrue: return adopt(ctx, JS_TRUE);
    case kNumber: {
      double x = 0;
      if (r.readDouble(x)) return adopt(ctx, JS_NewFloat64(ctx, x));
      break;
    }
    case kString: {
      String s;
      if (r.readString(s)) return adopt(ctx, newString(ctx, s));
      break;
    }
    default: break;
  }
  es.throwDOMException(DOMExceptionCode::DataCloneError, "The serialized data is corrupt.");
  return ScriptValue();
}

#endif  // CPP_HTML_ENABLE_JS

}  // namespace web::js
