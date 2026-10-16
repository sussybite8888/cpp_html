// Structured serialization (docs/design/js.md §8, HTML §2.7).
//
// Public header: no QuickJS types (the JSValue entry points are in
// js/binding_support.h-level code: StructuredSerializer::serializeJS).
// SerializedScriptValue is ThreadSafeRefCounted and runtime-independent, so
// worker and page runtimes exchange it (postMessage, history state,
// structuredClone, IndexedDB, BroadcastChannel). Platform objects take part
// through WrapperTypeInfo::serializable (SerializableOps). With JS compiled
// out only the C++-level API works (no_js.cpp).
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "js/value.h"

struct JSContext;

namespace web::js {

class Realm;

// The serialized form: a byte stream plus out-of-band attachments (blob data,
// image bitmaps, transferred array buffers and message ports), all safe to
// hand to another thread.
class SerializedScriptValue final : public ThreadSafeRefCounted<SerializedScriptValue> {
 public:
  static RefPtr<SerializedScriptValue> create(Bytes data = {});
  static RefPtr<SerializedScriptValue> nullValue();  // serializes `null`
  const Bytes& data() const { return data_; }
  Bytes& mutableData() { return data_; }
  std::vector<RefPtr<ThreadSafeRefCountedBase>>& attachments() { return attachments_; }
  const std::vector<RefPtr<ThreadSafeRefCountedBase>>& attachments() const { return attachments_; }
  std::vector<Bytes>& transferredArrayBuffers() { return arrayBuffers_; }

 private:
  SerializedScriptValue() = default;
  Bytes data_;
  std::vector<RefPtr<ThreadSafeRefCountedBase>> attachments_;
  std::vector<Bytes> arrayBuffers_;
};

// Writer/reader handed to SerializableOps (platform objects write their own
// fields; HTML §2.7.3 serialization steps).
class SerializedWriter {
 public:
  explicit SerializedWriter(SerializedScriptValue& target) : target_(target) {}
  void writeUint32(uint32_t v);
  void writeUint64(uint64_t v);
  void writeDouble(double v);
  void writeString(const String& s);
  void writeBytes(ByteSpan bytes);
  uint32_t addAttachment(RefPtr<ThreadSafeRefCountedBase> attachment);  // returns its index

 private:
  SerializedScriptValue& target_;
};

class SerializedReader {
 public:
  explicit SerializedReader(const SerializedScriptValue& source) : source_(source) {}
  bool readUint32(uint32_t& v);
  bool readUint64(uint64_t& v);
  bool readDouble(double& v);
  bool readString(String& s);
  bool readBytes(Bytes& bytes);
  bool readTag(uint8_t& tag);  // one byte
  ThreadSafeRefCountedBase* attachment(uint32_t index) const;
  bool atEnd() const { return pos_ >= source_.data().size(); }

 private:
  const SerializedScriptValue& source_;
  size_t pos_ = 0;
};

// [Transferable] steps record what moves (HTML §2.7.6).
class TransferWriter {
 public:
  explicit TransferWriter(SerializedScriptValue& target) : target_(target) {}
  uint32_t addTransferred(RefPtr<ThreadSafeRefCountedBase> state);

 private:
  SerializedScriptValue& target_;
};

class StructuredSerializer {
 public:
  // StructuredSerializeWithTransfer (HTML §2.7.5): primitives, wrappers of
  // primitives, Date, RegExp, ArrayBuffer (transfer detaches), views, Map,
  // Set, Array, plain objects, Error types, BigInt and [Serializable] /
  // [Transferable] platform objects. DataCloneError on anything else.
  static RefPtr<SerializedScriptValue> serialize(Realm& realm, const ScriptValue& value,
                                                 const std::vector<ScriptValue>& transfer, ExceptionState& es);
  // StructuredDeserializeWithTransfer (HTML §2.7.6) into `realm`.
  static ScriptValue deserialize(Realm& realm, const SerializedScriptValue& value, ExceptionState& es);
};

}  // namespace web::js
