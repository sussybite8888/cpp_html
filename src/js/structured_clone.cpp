// Structured serialization (docs/design/js.md §8, HTML §2.7). Owner:
// js-runtime-gc.
//
// The SerializedScriptValue container, writer and reader are JS-independent
// and compile in both modes; the serializer and deserializer are JS-only
// (no_js.cpp has the inert variant). Every abstract operation HTML uses
// (MapData iteration, [[DateValue]], [[OriginalSource]], ...) goes through
// the realm's intrinsics captured at creation, never through properties
// script can replace. The deserializer treats its input as hostile: every
// count is bounded by the bytes left, every reference by the objects
// created so far, every view by its buffer, the nesting by kMaxDepth.
// Deliberate deviations: nesting deeper than kMaxDepth throws a
// DataCloneError (V8 throws a RangeError from its stack check), and a
// deserialized resizable ArrayBuffer's maxByteLength is capped at 1 GiB.
#include "js/structured_clone.h"

#include <cstring>

#if CPP_HTML_ENABLE_JS
#include <cmath>
#include <unordered_map>

#include "dom/execution_context.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"
#include "js/wrapper.h"
#endif

namespace web::js {

namespace {

constexpr uint8_t kMagic = 0xFE;
constexpr uint8_t kVersion = 1;

enum Tag : uint8_t {
  kUndefined = 0, kNull = 1, kFalse = 2, kTrue = 3, kNumber = 4, kString = 5, kBigInt = 6, kObjectRef = 7,
  kBooleanObject = 8, kNumberObject = 9, kStringObject = 10, kBigIntObject = 11, kDate = 12, kRegExp = 13,
  kArrayBuffer = 14, kTypedArray = 15, kDataView = 16, kMap = 17, kSet = 18, kArray = 19, kObject = 20,
  kError = 21, kPlatformObject = 22, kTransferred = 23, kResizableArrayBuffer = 24,
};

void writeHeader(Bytes& d, uint32_t tableOffset) {
  d.push_back(kMagic);
  d.push_back(kVersion);
  for (int i = 0; i < 4; ++i) d.push_back(static_cast<uint8_t>(tableOffset >> (8 * i)));
}

}  // namespace

// --- container ------------------------------------------------------------------------

RefPtr<SerializedScriptValue> SerializedScriptValue::create(Bytes data) {
  RefPtr<SerializedScriptValue> v = adoptRef(new SerializedScriptValue());
  v->data_ = std::move(data);
  return v;
}

RefPtr<SerializedScriptValue> SerializedScriptValue::nullValue() {
  Bytes d;
  writeHeader(d, 0);
  d.push_back(kNull);
  return create(std::move(d));
}

RefPtr<SerializedScriptValue> SerializedScriptValue::undefinedValue() {
  Bytes d;
  writeHeader(d, 0);
  d.push_back(kUndefined);
  return create(std::move(d));
}

// --- writer / reader -------------------------------------------------------------------

void SerializedWriter::writeUint8(uint8_t v) { target_.mutableData().push_back(v); }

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

size_t SerializedWriter::position() const { return target_.data().size(); }

uint32_t TransferWriter::addTransferred(RefPtr<ThreadSafeRefCountedBase> state) {
  target_.attachments().push_back(std::move(state));
  return static_cast<uint32_t>(target_.attachments().size() - 1);
}

// Every read is bounds-checked: serialized data may come from another agent.
bool SerializedReader::readUint32(uint32_t& v) {
  const Bytes& d = source_.data();
  if (remaining() < 4) return false;
  v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(d[pos_ + i]) << (8 * i);
  pos_ += 4;
  return true;
}

bool SerializedReader::readUint64(uint64_t& v) {
  const Bytes& d = source_.data();
  if (remaining() < 8) return false;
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
  if (!readUint32(length) || remaining() / 2 < length) return false;
  std::u16string units(length, u'\0');
  for (uint32_t i = 0; i < length; ++i) units[i] = static_cast<char16_t>(d[pos_ + 2 * i] | (d[pos_ + 2 * i + 1] << 8));
  pos_ += 2 * static_cast<size_t>(length);
  s = String(StringView(units));
  return true;
}

bool SerializedReader::readBytes(Bytes& bytes) {
  uint32_t length = 0;
  const Bytes& d = source_.data();
  if (!readUint32(length) || remaining() < length) return false;
  bytes.assign(d.begin() + static_cast<std::ptrdiff_t>(pos_), d.begin() + static_cast<std::ptrdiff_t>(pos_ + length));
  pos_ += length;
  return true;
}

ThreadSafeRefCountedBase* SerializedReader::attachment(uint32_t index) const {
  const auto& a = source_.attachments();
  return index < a.size() ? a[index].get() : nullptr;
}

bool SerializedReader::readTag(uint8_t& tag) {
  if (remaining() < 1) return false;
  tag = source_.data()[pos_++];
  return true;
}

size_t SerializedReader::limitTo(size_t length) {
  size_t old = limit_;
  limit_ = pos_ + std::min(length, remaining());
  return old;
}

void SerializedReader::restoreLimit(size_t limit, size_t skipTo) {
  limit_ = limit;
  pos_ = std::max(pos_, std::min(skipTo, end()));
}

#if CPP_HTML_ENABLE_JS

namespace {

constexpr size_t kHeaderSize = 6;  // magic, version, table offset
constexpr int kMaxDepth = 10000;
constexpr double kMaxResizableLength = 1073741824.0;  // 1 GiB (file comment)
constexpr int kTypedArrayElementSize[] = {1, 1, 1, 2, 2, 4, 4, 8, 8, 2, 4, 8};
constexpr int kTypedArrayTypeCount = 12;

const char* const kErrorNames[] = {"Error", "EvalError", "RangeError", "ReferenceError", "SyntaxError", "TypeError",
                                   "URIError"};

void dataCloneError(ExceptionState& es, const char* message) {
  if (!es.hadException()) es.throwDOMException(DOMExceptionCode::DataCloneError, String::fromUtf8(message));
}

JSValue callIntrinsic(JSContext* ctx, Realm& realm, Intrinsic i, JSValueConst self, int argc, JSValueConst* argv) {
  JSValueConst fn = realm.state().intrinsic(i);
  if (!JS_IsFunction(ctx, fn)) return JS_ThrowTypeError(ctx, "intrinsic unavailable");
  return JS_Call(ctx, fn, self, argc, argv);
}

// HTML §2.7.3 StructuredSerializeInternal and §2.7.5 with transfer.
class Serializer {
 public:
  Serializer(Realm& realm, SerializedScriptValue& out) : realm_(realm), ctx_(context(realm)), out_(out), w_(out) {}
  ~Serializer() {
    for (JSValue v : keep_) JS_FreeValue(ctx_, v);
  }

  bool run(JSValueConst value, const std::vector<ScriptValue>& transfer, ExceptionState& es) {
    writeHeader(out_.mutableData(), 0);
    if (!registerTransfers(transfer, es)) return false;  // §2.7.5 steps 1-2
    if (!write(value, es)) return false;                 // step 3
    return finishTransfers(es);                          // steps 4-5
  }

 private:
  bool capture(ExceptionState& es) {
    es.rethrowJSException();
    return false;
  }

  bool keepAndRegister(JSValueConst v) {
    keep_.push_back(JS_DupValue(ctx_, v));
    memory_.emplace(JS_VALUE_GET_PTR(v), nextId_++);
    return true;
  }

  bool registerTransfers(const std::vector<ScriptValue>& transfer, ExceptionState& es) {
    for (const ScriptValue& item : transfer) {
      JSValueConst t = raw(item);
      bool isBuffer = JS_IsArrayBuffer(t);
      WrapperData* data = isBuffer ? nullptr : wrapperDataOf(t);
      bool transferable = isBuffer || (data && data->type && data->type->serializable &&
                                       data->type->serializable->transfer);
      if (!transferable) {
        dataCloneError(es, "Value not transferable.");
        return false;
      }
      if (transferIndex_.count(JS_VALUE_GET_PTR(t))) {
        dataCloneError(es, "An object appears more than once in the transfer list.");
        return false;
      }
      transferIndex_.emplace(JS_VALUE_GET_PTR(t), static_cast<uint32_t>(transfers_.size()));
      transfers_.push_back(JS_DupValue(ctx_, t));
      keep_.push_back(transfers_.back());
    }
    return true;
  }

  bool finishTransfers(ExceptionState& es) {
    if (transfers_.empty()) return true;
    Bytes& d = out_.mutableData();
    uint32_t offset = static_cast<uint32_t>(d.size());
    w_.writeUint32(static_cast<uint32_t>(transfers_.size()));
    for (JSValueConst t : transfers_) {
      if (JS_IsArrayBuffer(t)) {
        size_t size = 0;
        uint8_t* bytes = JS_GetArrayBuffer(ctx_, &size, t);
        if (!bytes && JS_HasException(ctx_)) {  // step 5.1: detached
          JS_FreeValue(ctx_, JS_GetException(ctx_));
          dataCloneError(es, "An ArrayBuffer is detached and could not be cloned.");
          return false;
        }
        out_.transferredArrayBuffers().emplace_back(bytes, bytes + size);
        w_.writeUint8(0);
        w_.writeUint32(static_cast<uint32_t>(out_.transferredArrayBuffers().size() - 1));
        JS_DetachArrayBuffer(ctx_, t);  // step 5.4
      } else {
        WrapperData* data = wrapperDataOf(t);
        size_t before = out_.attachments().size();
        TransferWriter tw(out_);
        if (!data->type->serializable->transfer(*data->object, tw, es)) {
          dataCloneError(es, "The object could not be transferred.");
          return false;
        }
        w_.writeUint8(1);
        w_.writeString(String::fromUtf8(data->type->interfaceName));
        w_.writeUint32(static_cast<uint32_t>(before < out_.attachments().size() ? before : 0xffffffffu));
      }
    }
    for (int i = 0; i < 4; ++i) d[2 + i] = static_cast<uint8_t>(offset >> (8 * i));
    return true;
  }

  bool writeString(JSValueConst v, ExceptionState& es) {
    std::optional<String> s = toStringValue(ctx_, v);
    if (!s) return capture(es);
    w_.writeString(*s);
    return true;
  }

  bool writeBigInt(JSValueConst v, ExceptionState& es) {
    // Decimal text: lossless at any size (QuickJS has no limb accessors).
    JSValue text = JS_ToString(ctx_, v);
    if (JS_IsException(text)) return capture(es);
    bool ok = writeString(text, es);
    JS_FreeValue(ctx_, text);
    return ok;
  }

  // Own enumerable string-keyed properties (EnumerableOwnProperties(value,
  // key), re-checked with HasOwnProperty before each Get).
  bool writeProperties(JSValueConst v, ExceptionState& es) {
    JSPropertyEnum* tab = nullptr;
    uint32_t len = 0;
    if (JS_GetOwnPropertyNames(ctx_, &tab, &len, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) return capture(es);
    struct Entry {
      JSAtom atom;
      JSValue value;
    };
    std::vector<Entry> entries;
    bool ok = true;
    for (uint32_t i = 0; ok && i < len; ++i) {
      int has = JS_GetOwnProperty(ctx_, nullptr, v, tab[i].atom);
      if (has < 0) {
        ok = capture(es);
        break;
      }
      if (!has) continue;
      JSValue value = JS_GetProperty(ctx_, v, tab[i].atom);
      if (JS_IsException(value)) {
        ok = capture(es);
        break;
      }
      entries.push_back({JS_DupAtom(ctx_, tab[i].atom), value});
    }
    JS_FreePropertyEnum(ctx_, tab, len);
    if (ok) w_.writeUint32(static_cast<uint32_t>(entries.size()));
    for (Entry& e : entries) {
      if (ok) {
        JSValue key = JS_AtomToString(ctx_, e.atom);
        ok = !JS_IsException(key) && writeString(key, es) && write(e.value, es);
        if (JS_IsException(key)) ok = capture(es);
        JS_FreeValue(ctx_, key);
      }
      JS_FreeAtom(ctx_, e.atom);
      JS_FreeValue(ctx_, e.value);
    }
    return ok;
  }

  // Map / Set entries copied first through the intrinsic forEach
  // ("copiedList", HTML §2.7.3 step 26.1-26.2), then serialized.
  bool writeCollection(JSValueConst v, bool isMap, ExceptionState& es) {
    std::vector<JSValue> items;
    JSValue sink = JS_NewArray(ctx_);
    auto collect = [](JSContext* c, JSValueConst, int argc, JSValueConst* argv, int magic, JSValueConst* data) -> JSValue {
      // forEach callback (value, key): Maps keep [key, value].
      JSValueConst list = data[0];
      int64_t n = 0;
      JS_GetLength(c, list, &n);
      if (magic) {
        JS_SetPropertyInt64(c, list, n, JS_DupValue(c, argc > 1 ? argv[1] : JS_UNDEFINED));
        JS_SetPropertyInt64(c, list, n + 1, JS_DupValue(c, argc > 0 ? argv[0] : JS_UNDEFINED));
      } else {
        JS_SetPropertyInt64(c, list, n, JS_DupValue(c, argc > 0 ? argv[0] : JS_UNDEFINED));
      }
      return JS_UNDEFINED;
    };
    JSValue fn = JS_NewCFunctionData(ctx_, collect, 2, isMap ? 1 : 0, 1, &sink);
    JSValue r = callIntrinsic(ctx_, realm_, isMap ? Intrinsic::MapForEach : Intrinsic::SetForEach, v, 1, &fn);
    JS_FreeValue(ctx_, fn);
    bool ok = !JS_IsException(r) || capture(es);
    JS_FreeValue(ctx_, r);
    int64_t n = 0;
    if (ok) JS_GetLength(ctx_, sink, &n);
    if (ok) w_.writeUint32(static_cast<uint32_t>(isMap ? n / 2 : n));
    for (int64_t i = 0; ok && i < n; ++i) {
      JSValue item = JS_GetPropertyInt64(ctx_, sink, i);
      ok = write(item, es);
      JS_FreeValue(ctx_, item);
    }
    JS_FreeValue(ctx_, sink);
    return ok;
  }

  bool writeArrayBuffer(JSValueConst v, ExceptionState& es) {
    size_t size = 0;
    uint8_t* bytes = JS_GetArrayBuffer(ctx_, &size, v);
    if (!bytes && JS_HasException(ctx_)) {
      JS_FreeValue(ctx_, JS_GetException(ctx_));
      dataCloneError(es, "An ArrayBuffer is detached and could not be cloned.");
      return false;
    }
    JSValue resizable = callIntrinsic(ctx_, realm_, Intrinsic::ArrayBufferResizable, v, 0, nullptr);
    bool isResizable = JS_ToBool(ctx_, resizable) > 0;
    if (JS_IsException(resizable)) JS_FreeValue(ctx_, JS_GetException(ctx_));
    JS_FreeValue(ctx_, resizable);
    if (isResizable) {
      JSValue max = callIntrinsic(ctx_, realm_, Intrinsic::ArrayBufferMaxByteLength, v, 0, nullptr);
      double maxLength = 0;
      if (JS_IsException(max) || JS_ToFloat64(ctx_, &maxLength, max) < 0) {
        JS_FreeValue(ctx_, max);
        return capture(es);
      }
      JS_FreeValue(ctx_, max);
      w_.writeUint8(kResizableArrayBuffer);
      w_.writeDouble(maxLength);
    } else {
      w_.writeUint8(kArrayBuffer);
    }
    w_.writeBytes(ByteSpan(bytes, size));
    return true;
  }

  bool writeView(JSValueConst v, int typedArrayType, ExceptionState& es) {
    JSValue buffer;
    double offset = 0, length = 0;
    if (typedArrayType >= 0) {
      size_t off = 0, len = 0, perElement = 1;
      buffer = JS_GetTypedArrayBuffer(ctx_, v, &off, &len, &perElement);
      offset = static_cast<double>(off);
      length = static_cast<double>(perElement ? len / perElement : 0);
    } else {
      buffer = JS_GetPropertyStr(ctx_, v, "buffer");
      JSValue o = JS_GetPropertyStr(ctx_, v, "byteOffset");
      JSValue l = JS_GetPropertyStr(ctx_, v, "byteLength");
      bool bad = JS_IsException(o) || JS_IsException(l) || JS_ToFloat64(ctx_, &offset, o) < 0 ||
                 JS_ToFloat64(ctx_, &length, l) < 0;
      JS_FreeValue(ctx_, o);
      JS_FreeValue(ctx_, l);
      if (bad) {
        JS_FreeValue(ctx_, buffer);
        if (JS_HasException(ctx_)) JS_FreeValue(ctx_, JS_GetException(ctx_));
        dataCloneError(es, "An ArrayBuffer view is out of bounds.");  // a detached buffer
        return false;
      }
    }
    if (JS_IsException(buffer)) {
      JS_FreeValue(ctx_, JS_GetException(ctx_));
      dataCloneError(es, "An ArrayBuffer view is out of bounds.");
      return false;
    }
    w_.writeUint8(typedArrayType >= 0 ? kTypedArray : kDataView);
    if (typedArrayType >= 0) w_.writeUint8(static_cast<uint8_t>(typedArrayType));
    w_.writeDouble(offset);
    w_.writeDouble(length);
    bool ok = write(buffer, es);  // the buffer is its own memory entry
    JS_FreeValue(ctx_, buffer);
    return ok;
  }

  bool writeError(JSValueConst v, ExceptionState& es) {
    // HTML §2.7.3 step 17: the name (one of the seven, else "Error") and
    // the message of an own data property; the stack as V8 does.
    JSValue nameValue = JS_GetPropertyStr(ctx_, v, "name");
    if (JS_IsException(nameValue)) return capture(es);
    std::optional<String> name = JS_IsUndefined(nameValue) ? std::optional<String>() : toStringValue(ctx_, nameValue);
    JS_FreeValue(ctx_, nameValue);
    if (!name && JS_HasException(ctx_)) return capture(es);
    uint8_t nameIndex = 0;
    for (uint8_t i = 0; name && i < 7; ++i) {
      if (*name == String(kErrorNames[i])) nameIndex = i;
    }
    w_.writeUint8(kError);
    w_.writeUint8(nameIndex);
    for (const char* field : {"message", "stack"}) {
      JSAtom atom = JS_NewAtom(ctx_, field);
      JSPropertyDescriptor desc;
      int has = JS_GetOwnProperty(ctx_, &desc, v, atom);
      JS_FreeAtom(ctx_, atom);
      if (has < 0) return capture(es);
      bool isData = has > 0 && !(desc.flags & JS_PROP_GETSET);
      if (has > 0) {
        JS_FreeValue(ctx_, desc.getter);
        JS_FreeValue(ctx_, desc.setter);
      }
      std::optional<String> text;
      if (isData) text = toStringValue(ctx_, desc.value);
      if (has > 0) JS_FreeValue(ctx_, desc.value);
      if (isData && !text) return capture(es);
      w_.writeUint8(text ? 1 : 0);
      if (text) w_.writeString(*text);
    }
    return true;
  }

  bool writePlatformObject(JSValueConst v, WrapperData& data, ExceptionState& es) {
    const SerializableOps* ops = data.type ? data.type->serializable : nullptr;
    if (!ops || !ops->serialize) {
      dataCloneError(es, "The object could not be cloned.");  // step 19
      return false;
    }
    keepAndRegister(v);
    w_.writeUint8(kPlatformObject);
    w_.writeString(String::fromUtf8(data.type->interfaceName));
    size_t lengthAt = out_.data().size();
    w_.writeUint32(0);
    if (!ops->serialize(*data.object, w_, es)) {
      dataCloneError(es, "The object could not be cloned.");
      return false;
    }
    auto length = static_cast<uint32_t>(out_.data().size() - lengthAt - 4);
    for (int i = 0; i < 4; ++i) out_.mutableData()[lengthAt + i] = static_cast<uint8_t>(length >> (8 * i));
    return true;
  }

  bool write(JSValueConst v, ExceptionState& es) {
    // Steps 3-4: primitives.
    if (JS_IsUndefined(v)) return w_.writeUint8(kUndefined), true;
    if (JS_IsNull(v)) return w_.writeUint8(kNull), true;
    if (JS_IsBool(v)) return w_.writeUint8(JS_VALUE_GET_BOOL(v) ? kTrue : kFalse), true;
    if (JS_IsNumber(v)) {
      double x = 0;
      JS_ToFloat64(ctx_, &x, v);
      w_.writeUint8(kNumber);
      w_.writeDouble(x);
      return true;
    }
    if (JS_IsString(v)) {
      w_.writeUint8(kString);
      return writeString(v, es);
    }
    if (JS_IsBigInt(v)) {
      w_.writeUint8(kBigInt);
      return writeBigInt(v, es);
    }
    if (!JS_IsObject(v)) {
      dataCloneError(es, "A Symbol could not be cloned.");
      return false;
    }
    // Step 1: memory (and the transfer list).
    void* key = JS_VALUE_GET_PTR(v);
    if (auto t = transferIndex_.find(key); t != transferIndex_.end()) {
      w_.writeUint8(kTransferred);
      w_.writeUint32(t->second);
      return true;
    }
    if (auto m = memory_.find(key); m != memory_.end()) {
      w_.writeUint8(kObjectRef);
      w_.writeUint32(m->second);
      return true;
    }
    if (depth_ >= kMaxDepth) {
      dataCloneError(es, "The object is nested too deeply to be cloned.");
      return false;
    }
    struct Depth {
      int& d;
      explicit Depth(int& x) : d(x) { ++d; }
      ~Depth() { --d; }
    } depth(depth_);
    Runtime::State& rs = realm_.runtime().state();
    JSClassID cls = JS_GetClassID(v);
    // Steps 6-9: primitive wrapper objects.
    if (cls == rs.booleanClass || cls == rs.numberClass || cls == rs.stringClass || cls == rs.bigIntClass) {
      Intrinsic i = cls == rs.booleanClass  ? Intrinsic::BooleanValueOf
                    : cls == rs.numberClass ? Intrinsic::NumberValueOf
                    : cls == rs.stringClass ? Intrinsic::StringValueOf
                                            : Intrinsic::BigIntValueOf;
      JSValue prim = callIntrinsic(ctx_, realm_, i, v, 0, nullptr);
      if (JS_IsException(prim)) return capture(es);
      keepAndRegister(v);
      bool ok = true;
      if (cls == rs.booleanClass) {
        w_.writeUint8(kBooleanObject);
        w_.writeUint8(JS_ToBool(ctx_, prim) > 0 ? 1 : 0);
      } else if (cls == rs.numberClass) {
        double x = 0;
        JS_ToFloat64(ctx_, &x, prim);
        w_.writeUint8(kNumberObject);
        w_.writeDouble(x);
      } else if (cls == rs.stringClass) {
        w_.writeUint8(kStringObject);
        ok = writeString(prim, es);
      } else {
        w_.writeUint8(kBigIntObject);
        ok = writeBigInt(prim, es);
      }
      JS_FreeValue(ctx_, prim);
      return ok;
    }
    if (JS_IsDate(v)) {  // step 10
      JSValue t = callIntrinsic(ctx_, realm_, Intrinsic::DateGetTime, v, 0, nullptr);
      double ms = 0;
      if (JS_IsException(t) || JS_ToFloat64(ctx_, &ms, t) < 0) {
        JS_FreeValue(ctx_, t);
        return capture(es);
      }
      JS_FreeValue(ctx_, t);
      keepAndRegister(v);
      w_.writeUint8(kDate);
      w_.writeDouble(ms);
      return true;
    }
    if (JS_IsRegExp(v)) {  // step 11
      JSValue source = callIntrinsic(ctx_, realm_, Intrinsic::RegExpSourceGetter, v, 0, nullptr);
      JSValue flags = callIntrinsic(ctx_, realm_, Intrinsic::RegExpFlagsGetter, v, 0, nullptr);
      bool ok = !JS_IsException(source) && !JS_IsException(flags);
      if (ok) {
        keepAndRegister(v);
        w_.writeUint8(kRegExp);
        ok = writeString(source, es) && writeString(flags, es);
      } else {
        capture(es);
      }
      JS_FreeValue(ctx_, source);
      JS_FreeValue(ctx_, flags);
      return ok;
    }
    if (JS_IsArrayBuffer(v)) {  // step 12
      keepAndRegister(v);
      return writeArrayBuffer(v, es);
    }
    int typedArrayType = JS_GetTypedArrayType(v);
    if (typedArrayType >= 0 || JS_IsDataView(v)) {  // step 13
      keepAndRegister(v);
      return writeView(v, typedArrayType, es);
    }
    if (JS_IsMap(v) || JS_IsSet(v)) {  // steps 14-15
      bool isMap = JS_IsMap(v);
      keepAndRegister(v);
      w_.writeUint8(isMap ? kMap : kSet);
      return writeCollection(v, isMap, es);
    }
    if (JS_IsError(v)) {  // step 16
      keepAndRegister(v);
      return writeError(v, es);
    }
    if (JS_IsArray(v) && !JS_IsProxy(v)) {  // step 17
      int64_t length = 0;
      if (JS_GetLength(ctx_, v, &length) < 0) return capture(es);
      keepAndRegister(v);
      w_.writeUint8(kArray);
      w_.writeUint32(static_cast<uint32_t>(length));
      return writeProperties(v, es);
    }
    if (WrapperData* data = wrapperDataOf(v)) return writePlatformObject(v, *data, es);  // steps 18-19
    if (JS_IsFunction(ctx_, v)) {  // step 20
      dataCloneError(es, "A function could not be cloned.");
      return false;
    }
    // Steps 21-22: only ordinary objects without other internal slots.
    if (cls != rs.plainObjectClass || JS_IsProxy(v)) {
      dataCloneError(es, "The object could not be cloned.");
      return false;
    }
    keepAndRegister(v);  // step 24
    w_.writeUint8(kObject);
    return writeProperties(v, es);  // step 26
  }

  Realm& realm_;
  JSContext* ctx_;
  SerializedScriptValue& out_;
  SerializedWriter w_;
  std::unordered_map<void*, uint32_t> memory_;
  std::unordered_map<void*, uint32_t> transferIndex_;
  std::vector<JSValue> transfers_;
  std::vector<JSValue> keep_;  // every visited object stays alive (getters may drop them)
  uint32_t nextId_ = 0;
  int depth_ = 0;
};

// HTML §2.7.7 StructuredDeserialize and §2.7.6 with transfer.
class Deserializer {
 public:
  Deserializer(Realm& realm, const SerializedScriptValue& in) : realm_(realm), ctx_(context(realm)), in_(in), r_(in) {}
  ~Deserializer() {
    for (JSValue v : memory_) JS_FreeValue(ctx_, v);
    for (JSValue v : transferred_) JS_FreeValue(ctx_, v);
  }

  JSValue run(ExceptionState& es) {
    uint8_t magic = 0, version = 0;
    uint32_t tableOffset = 0;
    if (!r_.readUint8(magic) || magic != kMagic || !r_.readUint8(version) || version != kVersion ||
        !r_.readUint32(tableOffset))
      return corrupt(es);
    if (tableOffset) {
      if (tableOffset < kHeaderSize || tableOffset >= in_.data().size()) return corrupt(es);
      r_.seek(tableOffset);
      if (!readTransfers(es)) return JS_EXCEPTION;
      r_.seek(kHeaderSize);
    }
    return read(es);
  }

 private:
  JSValue corrupt(ExceptionState& es) {
    dataCloneError(es, "The serialized data is corrupt.");
    return JS_EXCEPTION;
  }
  JSValue fromPending(ExceptionState& es) {
    // A crafted value the engine rejected (bad RegExp flags, view bounds).
    if (JS_HasException(ctx_)) JS_FreeValue(ctx_, JS_GetException(ctx_));
    return corrupt(es);
  }

  // §2.7.6 step 3: the transferred objects exist before the value.
  bool readTransfers(ExceptionState& es) {
    uint32_t count = 0;
    if (!r_.readUint32(count) || count > r_.remaining()) return !JS_IsException(corrupt(es));
    for (uint32_t i = 0; i < count; ++i) {
      uint8_t kind = 0;
      uint32_t index = 0;
      if (!r_.readUint8(kind)) return !JS_IsException(corrupt(es));
      JSValue value = JS_UNDEFINED;
      if (kind == 0) {
        const auto& buffers = in_.transferredArrayBuffers();
        if (!r_.readUint32(index) || index >= buffers.size()) return !JS_IsException(corrupt(es));
        value = JS_NewArrayBufferCopy(ctx_, buffers[index].data(), buffers[index].size());
      } else if (kind == 1) {
        String name;
        if (!r_.readString(name) || !r_.readUint32(index)) return !JS_IsException(corrupt(es));
        const WrapperTypeInfo* type = wrapperTypeInfoByName(name.toUtf8().c_str());
        const SerializableOps* ops = type ? type->serializable : nullptr;
        if (!ops || !ops->receiveTransfer) return !JS_IsException(corrupt(es));
        RefPtr<RefCountedBase> object = ops->receiveTransfer(realm_, r_.attachment(index), es);
        value = wrap(object, es);
      } else {
        return !JS_IsException(corrupt(es));
      }
      if (JS_IsException(value)) {
        fromPending(es);
        return false;
      }
      transferred_.push_back(value);
    }
    return true;
  }

  JSValue wrap(const RefPtr<RefCountedBase>& object, ExceptionState& es) {
    auto* wrappable = dynamic_cast<ScriptWrappable*>(object.get());
    if (!wrappable || es.hadException()) return corrupt(es);
    JSValue v = toJS(realm_, wrappable);
    return JS_IsObject(v) ? v : (JS_FreeValue(ctx_, v), corrupt(es));
  }

  uint32_t reserve() {
    memory_.push_back(JS_UNDEFINED);
    return static_cast<uint32_t>(memory_.size() - 1);
  }
  JSValue remember(uint32_t id, JSValue v) {
    memory_[id] = JS_DupValue(ctx_, v);
    return v;
  }

  bool readStringValue(JSValue* out, ExceptionState& es) {
    String s;
    if (!r_.readString(s)) {
      corrupt(es);
      return false;
    }
    *out = newString(ctx_, s);
    return true;
  }

  JSValue bigIntFrom(const String& text, ExceptionState& es) {
    JSValue s = newString(ctx_, text);
    JSValue big = callIntrinsic(ctx_, realm_, Intrinsic::BigIntCtor, JS_UNDEFINED, 1, &s);
    JS_FreeValue(ctx_, s);
    if (JS_IsException(big)) return fromPending(es);
    return big;
  }

  // Properties: count, then (key, value) pairs, CreateDataProperty each.
  bool readProperties(JSValueConst target, ExceptionState& es) {
    uint32_t count = 0;
    if (!r_.readUint32(count) || count > r_.remaining()) return !JS_IsException(corrupt(es));
    for (uint32_t i = 0; i < count; ++i) {
      String key;
      if (!r_.readString(key)) return !JS_IsException(corrupt(es));
      JSValue value = read(es);
      if (JS_IsException(value)) return false;
      std::string utf8 = key.toUtf8();
      JSAtom atom = JS_NewAtomLen(ctx_, utf8.data(), utf8.size());
      int ok = atom == JS_ATOM_NULL ? -1 : JS_DefinePropertyValue(ctx_, target, atom, value, JS_PROP_C_W_E);
      if (atom != JS_ATOM_NULL) JS_FreeAtom(ctx_, atom);
      if (ok < 0) {
        fromPending(es);
        return false;
      }
    }
    return true;
  }

  JSValue readView(uint8_t tag, ExceptionState& es) {
    uint8_t type = 0;
    double offset = 0, length = 0;
    if (tag == kTypedArray && (!r_.readUint8(type) || type >= kTypedArrayTypeCount)) return corrupt(es);
    if (!r_.readDouble(offset) || !r_.readDouble(length)) return corrupt(es);
    uint32_t id = reserve();
    JSValue buffer = read(es);
    if (JS_IsException(buffer)) return buffer;
    size_t size = 0;
    bool isBuffer = JS_IsArrayBuffer(buffer);
    uint8_t* bytes = isBuffer ? JS_GetArrayBuffer(ctx_, &size, buffer) : nullptr;
    if (!bytes && JS_HasException(ctx_)) JS_FreeValue(ctx_, JS_GetException(ctx_));
    double elementSize = tag == kTypedArray ? kTypedArrayElementSize[type] : 1;
    // Bounds: offset + length * elementSize within the buffer, integral,
    // offset aligned to the element size (ECMA-262 §23.2.5.1.3).
    bool valid = isBuffer && offset >= 0 && length >= 0 && std::floor(offset) == offset &&
                 std::floor(length) == length && offset + length * elementSize <= static_cast<double>(size) &&
                 std::fmod(offset, elementSize) == 0;
    if (!valid) {
      JS_FreeValue(ctx_, buffer);
      return corrupt(es);
    }
    JSValue args[3] = {buffer, JS_NewFloat64(ctx_, offset), JS_NewFloat64(ctx_, length)};
    JSValue view = tag == kTypedArray
                       ? JS_NewTypedArray(ctx_, 3, args, static_cast<JSTypedArrayEnum>(type))
                       : JS_CallConstructor(ctx_, realm_.state().intrinsic(Intrinsic::DataViewCtor), 3, args);
    for (JSValue& a : args) JS_FreeValue(ctx_, a);
    if (JS_IsException(view)) return fromPending(es);
    return remember(id, view);
  }

  JSValue readError(ExceptionState& es) {
    uint8_t nameIndex = 0;
    if (!r_.readUint8(nameIndex) || nameIndex >= 7) return corrupt(es);
    uint32_t id = reserve();
    JSValueConst ctor = realm_.state().intrinsic(static_cast<Intrinsic>(static_cast<int>(Intrinsic::Error) + nameIndex));
    JSValue error = JS_CallConstructor(ctx_, ctor, 0, nullptr);
    if (JS_IsException(error)) return fromPending(es);
    for (const char* field : {"message", "stack"}) {
      uint8_t present = 0;
      if (!r_.readUint8(present) || present > 1) {
        JS_FreeValue(ctx_, error);
        return corrupt(es);
      }
      if (present) {
        JSValue text;
        if (!readStringValue(&text, es)) {
          JS_FreeValue(ctx_, error);
          return JS_EXCEPTION;
        }
        // CreateNonEnumerableDataPropertyOrThrow.
        JS_DefinePropertyValueStr(ctx_, error, field, text, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
      }
    }
    return remember(id, error);
  }

  JSValue readPlatformObject(ExceptionState& es) {
    String name;
    uint32_t length = 0;
    if (!r_.readString(name) || !r_.readUint32(length) || length > r_.remaining()) return corrupt(es);
    const WrapperTypeInfo* type = wrapperTypeInfoByName(name.toUtf8().c_str());
    const SerializableOps* ops = type ? type->serializable : nullptr;
    if (!ops || !ops->deserialize) return corrupt(es);
    uint32_t id = reserve();
    size_t end = r_.position() + length;
    size_t limit = r_.limitTo(length);
    RefPtr<RefCountedBase> object = ops->deserialize(realm_, r_, es);
    r_.restoreLimit(limit, end);
    JSValue v = wrap(object, es);
    if (JS_IsException(v)) return v;
    return remember(id, v);
  }

  JSValue read(ExceptionState& es) {
    if (depth_ >= kMaxDepth) return corrupt(es);
    struct Depth {
      int& d;
      explicit Depth(int& x) : d(x) { ++d; }
      ~Depth() { --d; }
    } depth(depth_);
    uint8_t tag = 0;
    if (!r_.readTag(tag)) return corrupt(es);
    switch (tag) {
      case kUndefined: return JS_UNDEFINED;
      case kNull: return JS_NULL;
      case kFalse: return JS_FALSE;
      case kTrue: return JS_TRUE;
      case kNumber: {
        double x = 0;
        return r_.readDouble(x) ? JS_NewFloat64(ctx_, x) : corrupt(es);
      }
      case kString: {
        JSValue s;
        return readStringValue(&s, es) ? s : JS_EXCEPTION;
      }
      case kBigInt: {
        String text;
        return r_.readString(text) ? bigIntFrom(text, es) : corrupt(es);
      }
      case kObjectRef: {
        uint32_t id = 0;
        if (!r_.readUint32(id) || id >= memory_.size() || JS_IsUndefined(memory_[id])) return corrupt(es);
        return JS_DupValue(ctx_, memory_[id]);
      }
      case kTransferred: {
        uint32_t index = 0;
        if (!r_.readUint32(index) || index >= transferred_.size()) return corrupt(es);
        return JS_DupValue(ctx_, transferred_[index]);
      }
      case kBooleanObject:
      case kNumberObject:
      case kStringObject:
      case kBigIntObject: {
        JSValue prim = JS_UNDEFINED;
        if (tag == kBooleanObject) {
          uint8_t b = 0;
          if (!r_.readUint8(b) || b > 1) return corrupt(es);
          prim = JS_NewBool(ctx_, b);
        } else if (tag == kNumberObject) {
          double x = 0;
          if (!r_.readDouble(x)) return corrupt(es);
          prim = JS_NewFloat64(ctx_, x);
        } else if (tag == kStringObject) {
          if (!readStringValue(&prim, es)) return JS_EXCEPTION;
        } else {
          String text;
          if (!r_.readString(text)) return corrupt(es);
          prim = bigIntFrom(text, es);
          if (JS_IsException(prim)) return prim;
        }
        uint32_t id = reserve();
        JSValue object = callIntrinsic(ctx_, realm_, Intrinsic::ObjectCtor, JS_UNDEFINED, 1, &prim);
        JS_FreeValue(ctx_, prim);
        if (JS_IsException(object)) return fromPending(es);
        return remember(id, object);
      }
      case kDate: {
        double ms = 0;
        if (!r_.readDouble(ms)) return corrupt(es);
        return remember(reserve(), JS_NewDate(ctx_, ms));
      }
      case kRegExp: {
        JSValue args[2];
        if (!readStringValue(&args[0], es)) return JS_EXCEPTION;
        if (!readStringValue(&args[1], es)) {
          JS_FreeValue(ctx_, args[0]);
          return JS_EXCEPTION;
        }
        uint32_t id = reserve();
        JSValue re = JS_CallConstructor(ctx_, realm_.state().intrinsic(Intrinsic::RegExpCtor), 2, args);
        JS_FreeValue(ctx_, args[0]);
        JS_FreeValue(ctx_, args[1]);
        if (JS_IsException(re)) return fromPending(es);
        return remember(id, re);
      }
      case kArrayBuffer:
      case kResizableArrayBuffer: {
        double maxLength = 0;
        if (tag == kResizableArrayBuffer && !r_.readDouble(maxLength)) return corrupt(es);
        Bytes bytes;
        if (!r_.readBytes(bytes)) return corrupt(es);
        uint32_t id = reserve();
        if (tag == kArrayBuffer) return remember(id, JS_NewArrayBufferCopy(ctx_, bytes.data(), bytes.size()));
        if (!(maxLength >= static_cast<double>(bytes.size())) || maxLength > kMaxResizableLength) return corrupt(es);
        JSValue options = JS_NewObject(ctx_);
        JS_SetPropertyStr(ctx_, options, "maxByteLength", JS_NewFloat64(ctx_, maxLength));
        JSValue args[2] = {JS_NewFloat64(ctx_, static_cast<double>(bytes.size())), options};
        JSValue buffer = JS_CallConstructor(ctx_, realm_.state().intrinsic(Intrinsic::ArrayBufferCtor), 2, args);
        JS_FreeValue(ctx_, args[0]);
        JS_FreeValue(ctx_, args[1]);
        if (JS_IsException(buffer)) return fromPending(es);
        size_t size = 0;
        if (uint8_t* data = JS_GetArrayBuffer(ctx_, &size, buffer); data && size == bytes.size())
          std::memcpy(data, bytes.data(), size);
        return remember(id, buffer);
      }
      case kTypedArray:
      case kDataView: return readView(tag, es);
      case kMap:
      case kSet: {
        bool isMap = tag == kMap;
        uint32_t count = 0;
        if (!r_.readUint32(count) || count > r_.remaining()) return corrupt(es);
        uint32_t id = reserve();
        JSValue collection = JS_CallConstructor(
            ctx_, realm_.state().intrinsic(isMap ? Intrinsic::MapCtor : Intrinsic::SetCtor), 0, nullptr);
        if (JS_IsException(collection)) return fromPending(es);
        remember(id, collection);
        for (uint32_t i = 0; i < count; ++i) {
          JSValue items[2] = {JS_UNDEFINED, JS_UNDEFINED};
          bool ok = true;
          for (int k = 0; ok && k < (isMap ? 2 : 1); ++k) {
            items[k] = read(es);
            ok = !JS_IsException(items[k]);
          }
          JSValue r = ok ? callIntrinsic(ctx_, realm_, isMap ? Intrinsic::MapSet : Intrinsic::SetAdd, collection,
                                         isMap ? 2 : 1, items)
                         : JS_EXCEPTION;
          for (JSValue& item : items) JS_FreeValue(ctx_, item);
          if (JS_IsException(r)) {
            JS_FreeValue(ctx_, collection);
            return ok ? fromPending(es) : JS_EXCEPTION;
          }
          JS_FreeValue(ctx_, r);
        }
        return collection;
      }
      case kArray:
      case kObject: {
        uint32_t length = 0;
        if (tag == kArray && !r_.readUint32(length)) return corrupt(es);
        uint32_t id = reserve();
        JSValue object = tag == kArray ? JS_NewArray(ctx_) : JS_NewObject(ctx_);
        if (JS_IsException(object)) return fromPending(es);
        if (tag == kArray && JS_SetLength(ctx_, object, length) < 0) {
          JS_FreeValue(ctx_, object);
          return fromPending(es);
        }
        remember(id, object);
        if (!readProperties(object, es)) {
          JS_FreeValue(ctx_, object);
          return JS_EXCEPTION;
        }
        return object;
      }
      case kError: return readError(es);
      case kPlatformObject: return readPlatformObject(es);
      default: return corrupt(es);
    }
  }

  Realm& realm_;
  JSContext* ctx_;
  const SerializedScriptValue& in_;
  SerializedReader r_;
  std::vector<JSValue> memory_;       // ids in creation order (counted)
  std::vector<JSValue> transferred_;  // the transfer list's new objects (counted)
  int depth_ = 0;
};

}  // namespace

RefPtr<SerializedScriptValue> StructuredSerializer::serialize(Realm& realm, const ScriptValue& value,
                                                              const std::vector<ScriptValue>& transfer,
                                                              ExceptionState& es) {
  if (!realm.isAlive()) return SerializedScriptValue::undefinedValue();
  RefPtr<SerializedScriptValue> out = SerializedScriptValue::create();
  Serializer serializer(realm, *out);
  if (!serializer.run(raw(value), transfer, es)) {
    if (!es.hadException()) dataCloneError(es, "The value could not be cloned.");
    return nullptr;
  }
  return out;
}

RefPtr<SerializedScriptValue> StructuredSerializer::serializeForStorage(Realm& realm, const ScriptValue& value,
                                                                        ExceptionState& es) {
  return serialize(realm, value, {}, es);
}

ScriptValue StructuredSerializer::deserialize(Realm& realm, const SerializedScriptValue& value, ExceptionState& es) {
  if (!realm.isAlive()) return ScriptValue();
  JSContext* ctx = context(realm);
  Deserializer deserializer(realm, value);
  JSValue result = deserializer.run(es);
  if (JS_IsException(result)) {
    if (es.isJSException()) {
      // A JS exception from a platform deserializer stays a DataCloneError
      // for the caller (the data, not script, was at fault).
      JS_FreeValue(ctx, JS_GetException(ctx));
      es.clear();
    }
    if (!es.hadException()) dataCloneError(es, "The serialized data is corrupt.");
    return ScriptValue();
  }
  return adopt(ctx, result);
}

// HTML §2.7.8 structuredClone(value, options): serialize with the transfer
// list, deserialize into this's relevant realm.
ScriptValue structuredClone(dom::ExecutionContext& context, const ScriptValue& value,
                            const StructuredSerializeOptions& options, ExceptionState& es) {
  Realm* realm = Realm::forExecutionContext(context);
  if (!realm || !realm->isAlive()) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "The realm is gone.");
    return ScriptValue();
  }
  RefPtr<SerializedScriptValue> serialized = StructuredSerializer::serialize(*realm, value, options.transfer, es);
  if (!serialized) return ScriptValue();
  return StructuredSerializer::deserialize(*realm, *serialized, es);
}

#endif  // CPP_HTML_ENABLE_JS

}  // namespace web::js
