// File API: Blob, File, FileList, FileReader (File API §3-§7). Owner after wave 0: webapi-url-encoding-file.
// Wave 0: Blob/File/FileList hold their bytes (parts are flattened at construction) and slice() is real; the
// promise readers (text/arrayBuffer/bytes) settle immediately; stream() and FileReader are stubs.
#pragma once

#include "webapi/webapi_types.h"

namespace web::webapi {

// One BlobPart (File API §3.1): a string (USVString, UTF-8 encoded), bytes (BufferSource) or another Blob.
using BlobPart = std::variant<String, Bytes, RefPtr<Blob>>;
enum class EndingType : uint8_t { Transparent, Native };
struct BlobPropertyBag {
  String type = String::emptyString();
  EndingType endings = EndingType::Transparent;
};

class Blob : public RefCounted<Blob>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Blob> create(dom::ExecutionContext&, const std::vector<BlobPart>& parts, const BlobPropertyBag&,
                             ExceptionState&);
  static RefPtr<Blob> create(RefPtr<SharedBuffer> bytes, const String& type);  // engine-internal
  ~Blob() override;

  uint64_t size() const { return data_ ? data_->size() : 0; }
  const String& type() const { return type_; }
  // File API §3.3.1 slice(): relative start/end clamp like Array.prototype.slice; contentType lowercased.
  RefPtr<Blob> slice(std::optional<int64_t> start, std::optional<int64_t> end,
                     const std::optional<String>& contentType) const;
  RefPtr<ReadableStream> stream(dom::ExecutionContext&);
  RefPtr<Promise> text(dom::ExecutionContext&);
  RefPtr<Promise> arrayBuffer(dom::ExecutionContext&);
  RefPtr<Promise> bytes(dom::ExecutionContext&);

  RefPtr<SharedBuffer> data() const { return data_; }
  virtual bool isFile() const { return false; }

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
  static RefPtr<File> create(dom::ExecutionContext&, const std::vector<BlobPart>& bits, const String& fileName,
                             const FilePropertyBag&, ExceptionState&);
  static RefPtr<File> create(RefPtr<SharedBuffer> bytes, const String& name, const String& type, int64_t lastModified);
  const String& name() const { return name_; }
  int64_t lastModified() const { return lastModified_; }
  String webkitRelativePath() const { return String::emptyString(); }
  bool isFile() const override { return true; }

 private:
  File(RefPtr<SharedBuffer> data, String type, String name, int64_t lastModified)
      : Blob(std::move(data), std::move(type)), name_(std::move(name)), lastModified_(lastModified) {}
  String name_;
  int64_t lastModified_;
};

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

 private:
  std::vector<RefPtr<File>> files_;
};

// File API §6 FileReader (an EventTarget; fires loadstart/progress/load/error/abort/loadend as tasks).
class FileReader final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class ReadyState : uint16_t { Empty = 0, Loading = 1, Done = 2 };
  static RefPtr<FileReader> create(dom::ExecutionContext&, ExceptionState&);
  ~FileReader() override;

  void readAsArrayBuffer(Blob&, ExceptionState&);
  void readAsBinaryString(Blob&, ExceptionState&);
  void readAsText(Blob&, const std::optional<String>& encoding, ExceptionState&);
  void readAsDataURL(Blob&, ExceptionState&);
  void abort();
  ReadyState readyState() const { return readyState_; }
  // `result` is a string, an ArrayBuffer or null: the binding converts it.
  const std::variant<std::monostate, String, Bytes>& result() const { return result_; }
  dom::Event* error() const { return nullptr; }  // DOMException in IDL; the owner stores it

  // ActiveScriptWrappable (ARCHITECTURE.md §6.5): observable while reading.
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return readyState_ == ReadyState::Loading; }

 private:
  explicit FileReader(dom::ExecutionContext& context) : context_(&context) {}
  dom::ExecutionContext* context_;
  ReadyState readyState_ = ReadyState::Empty;
  std::variant<std::monostate, String, Bytes> result_;
};

}  // namespace web::webapi
