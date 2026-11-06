// File API: Blob, File, FileList, FileReader (https://w3c.github.io/FileAPI/ §3-§7). Owner: webapi-url-encoding-file.
// Blobs are immutable byte buffers (`SharedBuffer`, shared with the blob URL store and fetch bodies).
#pragma once

#include "webapi/webapi_types.h"

namespace web::js {
class DOMException;
struct SerializableOps;
}  // namespace web::js

namespace web::webapi {

// One BlobPart (File API §3.1 (BufferSource or Blob or USVString)): bytes, another Blob or a string (UTF-8 encoded).
// The alternatives are in IDL order, the form the generated union conversion produces.
using BlobPart = std::variant<Bytes, RefPtr<Blob>, String>;
enum class EndingType : uint8_t { Transparent, Native };
struct BlobPropertyBag {
  String type = String::emptyString();
  EndingType endings = EndingType::Transparent;
};

class Blob : public RefCounted<Blob>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // §3.3.1 constructor: the parts are concatenated (strings converted with the line-ending option); `type` is kept
  // lowercase unless it holds a character outside U+0020..U+007E (then empty).
  static RefPtr<Blob> create(dom::ExecutionContext&, const std::optional<std::vector<BlobPart>>& parts,
                             const BlobPropertyBag&, ExceptionState&);
  static RefPtr<Blob> create(const std::vector<BlobPart>& parts, const BlobPropertyBag& options = {});
  static RefPtr<Blob> create(RefPtr<SharedBuffer> bytes, const String& type);  // engine-internal
  ~Blob() override;

  uint64_t size() const { return data_ ? data_->size() : 0; }
  const String& type() const { return type_; }
  // §3.3.2 slice(): relative start/end clamp like Array.prototype.slice; contentType normalized as `type`.
  RefPtr<Blob> slice(std::optional<int64_t> start, std::optional<int64_t> end,
                     const std::optional<String>& contentType) const;
  // §3.3.3-§3.3.6 read operations: promises that settle once the bytes were read.
  RefPtr<ReadableStream> stream(dom::ExecutionContext&);  // a native-source stream over the bytes
  RefPtr<Promise> text();                                 // UTF-8 decode (BOM removed)
  RefPtr<Promise> arrayBuffer();
  RefPtr<Promise> bytes();  // Uint8Array when scripting is on, an ArrayBuffer otherwise

  RefPtr<SharedBuffer> data() const { return data_; }
  virtual bool isFile() const { return false; }

  static const js::SerializableOps& serializableOps();  // [Serializable]: type and bytes (shared buffer attachment)
  // File API §3.1 "type" normalization used by every constructor and slice().
  static String normalizeType(const String& type);

 protected:
  Blob(RefPtr<SharedBuffer> data, String type) : data_(std::move(data)), type_(std::move(type)) {}
  static Bytes flatten(const std::vector<BlobPart>& parts, EndingType endings);

 private:
  RefPtr<SharedBuffer> data_;
  String type_;
};

struct FilePropertyBag : BlobPropertyBag {
  std::optional<int64_t> lastModified;
};

class File final : public Blob {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // §4.1 constructor: `fileName` has "/" replaced by ":" (as Chrome); lastModified defaults to the current time.
  static RefPtr<File> create(dom::ExecutionContext&, const std::vector<BlobPart>& bits, const String& fileName,
                             const FilePropertyBag&, ExceptionState&);
  static RefPtr<File> create(RefPtr<SharedBuffer> bytes, const String& name, const String& type, int64_t lastModified);
  const String& name() const { return name_; }
  int64_t lastModified() const { return lastModified_; }
  String webkitRelativePath() const { return String::emptyString(); }  // entries-api: no directory selection
  bool isFile() const override { return true; }

  static const js::SerializableOps& serializableOps();

 private:
  File(RefPtr<SharedBuffer> data, String type, String name, int64_t lastModified)
      : Blob(std::move(data), std::move(type)), name_(std::move(name)), lastModified_(lastModified) {}
  String name_;
  int64_t lastModified_;
};

// §5 FileList (a snapshot list of Files; HTMLInputElement.files returns one).
class FileList final : public RefCounted<FileList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<FileList> create(std::vector<RefPtr<File>> files) {
    auto list = makeRef<FileList>();
    list->files_ = std::move(files);
    return list;
  }
  unsigned length() const { return static_cast<unsigned>(files_.size()); }
  File* item(unsigned index) const { return index < files_.size() ? files_[index].get() : nullptr; }

  static const js::SerializableOps& serializableOps();

 private:
  std::vector<RefPtr<File>> files_;
};

// §6 FileReader (an EventTarget; fires loadstart/progress/load/error/abort/loadend as tasks on the context's
// loop). Reads run in chunks of kChunkBytes, one progress event per chunk.
class FileReader final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class ReadyState : uint16_t { Empty = 0, Loading = 1, Done = 2 };
  static constexpr size_t kChunkBytes = 256 * 1024;
  static RefPtr<FileReader> create(dom::ExecutionContext&, ExceptionState&);
  ~FileReader() override;

  // §6.2: InvalidStateError while a read is in progress.
  void readAsArrayBuffer(Blob&, ExceptionState&);
  void readAsBinaryString(Blob&, ExceptionState&);
  void readAsText(Blob&, const std::optional<String>& encoding, ExceptionState&);
  void readAsDataURL(Blob&, ExceptionState&);
  void abort();
  uint16_t readyState() const { return static_cast<uint16_t>(readyState_); }
  // `(DOMString or ArrayBuffer)?`
  std::optional<std::variant<String, Bytes>> result() const;
#if CPP_HTML_ENABLE_JS
  RefPtr<js::DOMException> error() const;  // always null: in-memory blobs are always readable
#endif
  dom::ExecutionContext& context() const { return *context_; }

  // Event handler IDL attributes (onloadstart, onprogress, onload, onabort, onerror, onloadend).
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
#define WEBAPI_FILE_READER_HANDLER(name)                                                                           \
  dom::EventListener* on##name() { return attributeEventHandler(AtomicString(#name)); }                            \
  void setOn##name(RefPtr<dom::EventListener> listener) { setAttributeEventHandler(AtomicString(#name), std::move(listener)); }
  WEBAPI_FILE_READER_HANDLER(loadstart)
  WEBAPI_FILE_READER_HANDLER(progress)
  WEBAPI_FILE_READER_HANDLER(load)
  WEBAPI_FILE_READER_HANDLER(abort)
  WEBAPI_FILE_READER_HANDLER(error)
  WEBAPI_FILE_READER_HANDLER(loadend)
#undef WEBAPI_FILE_READER_HANDLER

  // ActiveScriptWrappable (ARCHITECTURE.md §6.5): observable while reading.
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return readyState_ == ReadyState::Loading; }

 private:
  enum class Kind : uint8_t { ArrayBuffer, BinaryString, Text, DataURL };
  explicit FileReader(dom::ExecutionContext& context);
  void start(Blob&, Kind, const std::optional<String>& encoding, ExceptionState&);
  void step(uint64_t generation, size_t offset);  // one task of the read: progress chunk, then completion
  void fire(const char* type, bool lengthComputable = true, double loaded = 0, double total = 0);
  void finish(uint64_t generation);
  dom::ExecutionContext* context_;
  ReadyState readyState_ = ReadyState::Empty;
  std::optional<std::variant<String, Bytes>> result_;
#if CPP_HTML_ENABLE_JS
  RefPtr<js::DOMException> error_;
#endif
  // The read in progress.
  RefPtr<SharedBuffer> source_;
  String sourceType_, encodingLabel_;
  Kind kind_ = Kind::Text;
  uint64_t generation_ = 0;  // bumped by every start and abort: stale tasks do nothing
  std::vector<std::pair<AtomicString, RefPtr<dom::EventListener>>> handlers_;
};

}  // namespace web::webapi
