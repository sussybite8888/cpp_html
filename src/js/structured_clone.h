// Structured serialization (docs/design/js.md §8, HTML §2.7).
//
// Public header: no QuickJS types. SerializedScriptValue is
// ThreadSafeRefCounted and runtime-independent, so worker and page runtimes
// exchange it (postMessage, history state, structuredClone, IndexedDB,
// BroadcastChannel). Platform objects take part through
// WrapperTypeInfo::serializable (SerializableOps). With JS compiled out only
// the C++-level API works (no_js.cpp).
//
// Byte format (little endian; untrusted on input, every read is checked):
//   header  0xFE, version 1, uint32 offset of the transfer table (0: none)
//   value   one tag byte plus its payload (structured_clone.cpp); objects
//           get memory ids in first-visit order, later visits are id refs
//   table   uint32 count, then per transferred object: kind byte (0 array
//           buffer: uint32 index into transferredArrayBuffers(); 1 platform
//           object: interface name, uint32 attachment index)
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "js/value.h"

struct JSContext;

namespace web::dom {
class ExecutionContext;
}

namespace web::js {

class Realm;

// The serialized form: a byte stream plus out-of-band attachments (blob data,
// image bitmaps, transferred array buffers and message ports), all safe to
// hand to another thread.
class SerializedScriptValue final : public ThreadSafeRefCounted<SerializedScriptValue> {
 public:
  static RefPtr<SerializedScriptValue> create(Bytes data = {});
  static RefPtr<SerializedScriptValue> nullValue();       // serializes `null`
  static RefPtr<SerializedScriptValue> undefinedValue();  // serializes `undefined`
  const Bytes& data() const { return data_; }
  Bytes& mutableData() { return data_; }
  std::vector<RefPtr<ThreadSafeRefCountedBase>>& attachments() { return attachments_; }
  const std::vector<RefPtr<ThreadSafeRefCountedBase>>& attachments() const { return attachments_; }
  std::vector<Bytes>& transferredArrayBuffers() { return arrayBuffers_; }
  const std::vector<Bytes>& transferredArrayBuffers() const { return arrayBuffers_; }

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
  void writeUint8(uint8_t v);
  void writeUint32(uint32_t v);
  void writeUint64(uint64_t v);
  void writeDouble(double v);
  void writeString(const String& s);  // UTF-16 code units, lossless
  void writeBytes(ByteSpan bytes);
  uint32_t addAttachment(RefPtr<ThreadSafeRefCountedBase> attachment);  // returns its index
  size_t position() const;

 private:
  SerializedScriptValue& target_;
};

class SerializedReader {
 public:
  explicit SerializedReader(const SerializedScriptValue& source) : source_(source) {}
  bool readUint8(uint8_t& v) { return readTag(v); }
  bool readUint32(uint32_t& v);
  bool readUint64(uint64_t& v);
  bool readDouble(double& v);
  bool readString(String& s);
  bool readBytes(Bytes& bytes);
  bool readTag(uint8_t& tag);  // one byte
  ThreadSafeRefCountedBase* attachment(uint32_t index) const;
  bool atEnd() const { return pos_ >= end(); }
  size_t remaining() const { return pos_ < end() ? end() - pos_ : 0; }
  size_t position() const { return pos_; }
  // Bounds the reads to the next `length` bytes (a platform object's
  // payload); restore with the returned limit after skipping to it.
  size_t limitTo(size_t length);
  void restoreLimit(size_t limit, size_t skipTo);
  void seek(size_t position) { pos_ = position; }

 private:
  size_t end() const { return limit_ < source_.data().size() ? limit_ : source_.data().size(); }
  const SerializedScriptValue& source_;
  size_t pos_ = 0;
  size_t limit_ = static_cast<size_t>(-1);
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
  // StructuredSerializeForStorage (HTML §2.7.4): no transfer list.
  static RefPtr<SerializedScriptValue> serializeForStorage(Realm& realm, const ScriptValue& value,
                                                           ExceptionState& es);
  // StructuredDeserializeWithTransfer (HTML §2.7.6) into `realm`.
  static ScriptValue deserialize(Realm& realm, const SerializedScriptValue& value, ExceptionState& es);
};

// The WindowOrWorkerGlobalScope binding target (manifest js_core.json).
struct StructuredSerializeOptions {
  std::vector<ScriptValue> transfer;  // sequence<object> transfer = []
};
// HTML §2.7.8 structuredClone(value, options).
ScriptValue structuredClone(dom::ExecutionContext& context, const ScriptValue& value,
                            const StructuredSerializeOptions& options, ExceptionState& es);

}  // namespace web::js
