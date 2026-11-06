// File API §3-§5: Blob, File and FileList over immutable SharedBuffers. Owner: webapi-url-encoding-file.
#include "webapi/file/blob.h"

#include <algorithm>
#include <chrono>

#include "dom/execution_context.h"
#include "encoding/encoding.h"
#include "webapi/streams/streams.h"

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#include "js/structured_clone.h"
#include "js/wrapper.h"
#endif

namespace web::webapi {

Blob::~Blob() = default;

// File API §3.1 (the constructor's `type` steps): any character outside U+0020..U+007E makes the type empty,
// otherwise it is ASCII-lowercased.
String Blob::normalizeType(const String& type) {
  for (size_t i = 0; i < type.length(); ++i)
    if (type[i] < 0x20 || type[i] > 0x7E) return String::emptyString();
  return type.isNull() ? String::emptyString() : type.toLowerASCII();
}

namespace {
// File API §3.1.1 "convert line endings to native" (Chrome on Unix: LF): CRLF and lone CR become LF.
std::string toNativeLineEndings(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\r') {
      out.push_back('\n');
      if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}
}  // namespace

// File API §3.1.1 "process blob parts": strings are UTF-8 encoded (lone surrogates -> U+FFFD) after the optional
// line-ending conversion; byte sequences and Blobs append their bytes.
Bytes Blob::flatten(const std::vector<BlobPart>& parts, EndingType endings) {
  Bytes out;
  for (const BlobPart& part : parts) {
    if (const auto* s = std::get_if<String>(&part)) {
      std::string utf8 = encoding::utf8Encode(s->view());
      if (endings == EndingType::Native) utf8 = toNativeLineEndings(utf8);
      out.insert(out.end(), utf8.begin(), utf8.end());
    } else if (const auto* b = std::get_if<Bytes>(&part)) {
      out.insert(out.end(), b->begin(), b->end());
    } else if (const auto* blob = std::get_if<RefPtr<Blob>>(&part); blob && *blob && (*blob)->data()) {
      out.insert(out.end(), (*blob)->data()->bytes().begin(), (*blob)->data()->bytes().end());
    }
  }
  return out;
}

RefPtr<Blob> Blob::create(dom::ExecutionContext&, const std::optional<std::vector<BlobPart>>& parts,
                          const BlobPropertyBag& options, ExceptionState&) {
  return create(parts ? *parts : std::vector<BlobPart>(), options);
}
RefPtr<Blob> Blob::create(const std::vector<BlobPart>& parts, const BlobPropertyBag& options) {
  return adoptRef(new Blob(SharedBuffer::create(flatten(parts, options.endings)), normalizeType(options.type)));
}
RefPtr<Blob> Blob::create(RefPtr<SharedBuffer> bytes, const String& type) {
  return adoptRef(new Blob(bytes ? std::move(bytes) : SharedBuffer::create(Bytes()), type));
}

// File API §3.3.2 slice(): relativeStart/End are clamped like Array.prototype.slice (negative: from the end), the
// span is max(relativeEnd - relativeStart, 0) bytes, and contentType is normalized like `type`.
RefPtr<Blob> Blob::slice(std::optional<int64_t> start, std::optional<int64_t> end,
                         const std::optional<String>& contentType) const {
  int64_t total = static_cast<int64_t>(size());
  auto clamp = [total](int64_t v) { return v < 0 ? std::max<int64_t>(total + v, 0) : std::min(v, total); };
  int64_t from = start ? clamp(*start) : 0, to = std::max(from, end ? clamp(*end) : total);
  Bytes bytes;
  if (data_) bytes.assign(data_->bytes().begin() + from, data_->bytes().begin() + to);
  String t = contentType ? normalizeType(*contentType) : String::emptyString();
  return adoptRef(new Blob(SharedBuffer::create(std::move(bytes)), t));
}

namespace {
// A native stream source over the bytes (§3.3.3 stream(): "get stream" in chunks).
class BlobSource final : public UnderlyingSource {
 public:
  explicit BlobSource(RefPtr<SharedBuffer> data) : data_(std::move(data)) {}
  bool isByteSource() const override { return true; }
  RefPtr<Promise> pull(ReadableStreamController& controller) override {
    size_t total = data_ ? data_->size() : 0;
    if (offset_ >= total) {
      controller.close();
    } else {
      size_t n = std::min<size_t>(64 * 1024, total - offset_);
      controller.enqueueBytes(Bytes(data_->bytes().begin() + offset_, data_->bytes().begin() + offset_ + n));
      offset_ += n;
    }
    return Promise::resolved(PromiseValue());
  }
  RefPtr<Promise> cancel(const JSValueSlot&) override {
    offset_ = data_ ? data_->size() : 0;
    return Promise::resolved(PromiseValue());
  }

 private:
  RefPtr<SharedBuffer> data_;
  size_t offset_ = 0;
};

#if CPP_HTML_ENABLE_JS
// A Uint8Array over a copy of `bytes` in the realm of the running script.
PromiseValue uint8ArrayValue(const Bytes& bytes) {
  js::Realm* realm = js::Realm::current();
  if (!realm) return PromiseValue(bytes);
  JSContext* ctx = js::context(*realm);
  JSValue array = JS_NewUint8ArrayCopy(ctx, bytes.data(), bytes.size());
  if (JS_IsException(array)) {
    JS_FreeValue(ctx, JS_GetException(ctx));
    return PromiseValue(bytes);
  }
  return PromiseValue(js::adopt(ctx, array).slot());
}
#endif
}  // namespace

RefPtr<ReadableStream> Blob::stream(dom::ExecutionContext& context) {
  return ReadableStream::create(context, adoptRef(new BlobSource(data_)));
}
// §3.3.4-§3.3.7: "UTF-8 decode" removes a BOM; arrayBuffer() / bytes() fulfil with the bytes.
RefPtr<Promise> Blob::text() {
  return Promise::resolved(PromiseValue(encoding::utf8Decode(data_ ? data_->span() : ByteSpan())));
}
RefPtr<Promise> Blob::arrayBuffer() { return Promise::resolved(PromiseValue(data_ ? data_->bytes() : Bytes())); }
RefPtr<Promise> Blob::bytes() {
#if CPP_HTML_ENABLE_JS
  return Promise::resolved(uint8ArrayValue(data_ ? data_->bytes() : Bytes()));
#else
  return Promise::resolved(PromiseValue(data_ ? data_->bytes() : Bytes()));
#endif
}

// --- File (File API §4) -------------------------------------------------------------------------------------

namespace {
int64_t nowMilliseconds() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
}  // namespace

RefPtr<File> File::create(dom::ExecutionContext&, const std::vector<BlobPart>& bits, const String& fileName,
                          const FilePropertyBag& options, ExceptionState&) {
  return create(SharedBuffer::create(flatten(bits, options.endings)), fileName, normalizeType(options.type),
                options.lastModified.value_or(nowMilliseconds()));
}
RefPtr<File> File::create(RefPtr<SharedBuffer> bytes, const String& name, const String& type, int64_t lastModified) {
  return adoptRef(new File(bytes ? std::move(bytes) : SharedBuffer::create(Bytes()), type, name.replace('/', ':'), lastModified));
}

// --- structured serialization (HTML §2.7.3 serialization steps of Blob, File and FileList) ----------------------

#if CPP_HTML_ENABLE_JS
namespace {
bool writeBlobFields(Blob& blob, js::SerializedWriter& writer) {
  writer.writeString(blob.type());
  writer.writeUint32(writer.addAttachment(blob.data() ? blob.data() : SharedBuffer::create(Bytes())));
  return true;
}
bool writeFileFields(File& file, js::SerializedWriter& writer) {
  writeBlobFields(file, writer);
  writer.writeString(file.name());
  writer.writeDouble(static_cast<double>(file.lastModified()));
  return true;
}
RefPtr<File> readFile(js::SerializedReader& reader) {
  String type, name;
  uint32_t index = 0;
  double modified = 0;
  if (!reader.readString(type) || !reader.readUint32(index) || !reader.readString(name) || !reader.readDouble(modified)) return nullptr;
  auto* buffer = dynamic_cast<SharedBuffer*>(reader.attachment(index));
  if (!buffer) return nullptr;
  return File::create(RefPtr<SharedBuffer>(buffer), name, type, static_cast<int64_t>(modified));
}
RefPtr<RefCountedBase> corrupt(ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::DataCloneError, "The serialized File API object is corrupt.");
  return nullptr;
}
}  // namespace

const js::SerializableOps& Blob::serializableOps() {
  static const js::SerializableOps ops{
      [](ScriptWrappable& o, js::SerializedWriter& w, ExceptionState&) { return writeBlobFields(static_cast<Blob&>(o), w); },
      [](js::Realm&, js::SerializedReader& r, ExceptionState& es) -> RefPtr<RefCountedBase> {
        String type;
        uint32_t index = 0;
        if (!r.readString(type) || !r.readUint32(index)) return corrupt(es);
        auto* buffer = dynamic_cast<SharedBuffer*>(r.attachment(index));
        if (!buffer) return corrupt(es);
        return Blob::create(RefPtr<SharedBuffer>(buffer), type);
      },
      nullptr, nullptr};
  return ops;
}
const js::SerializableOps& File::serializableOps() {
  static const js::SerializableOps ops{
      [](ScriptWrappable& o, js::SerializedWriter& w, ExceptionState&) { return writeFileFields(static_cast<File&>(o), w); },
      [](js::Realm&, js::SerializedReader& r, ExceptionState& es) -> RefPtr<RefCountedBase> {
        RefPtr<File> f = readFile(r);
        return f ? RefPtr<RefCountedBase>(f) : corrupt(es);
      },
      nullptr, nullptr};
  return ops;
}
const js::SerializableOps& FileList::serializableOps() {
  static const js::SerializableOps ops{
      [](ScriptWrappable& o, js::SerializedWriter& w, ExceptionState&) {
        auto& list = static_cast<FileList&>(o);
        w.writeUint32(list.length());
        for (unsigned i = 0; i < list.length(); ++i) writeFileFields(*list.item(i), w);
        return true;
      },
      [](js::Realm&, js::SerializedReader& r, ExceptionState& es) -> RefPtr<RefCountedBase> {
        uint32_t count = 0;
        if (!r.readUint32(count) || count > r.remaining()) return corrupt(es);
        std::vector<RefPtr<File>> files;
        for (uint32_t i = 0; i < count; ++i) {
          RefPtr<File> f = readFile(r);
          if (!f) return corrupt(es);
          files.push_back(std::move(f));
        }
        return FileList::create(std::move(files));
      },
      nullptr, nullptr};
  return ops;
}
#endif

}  // namespace web::webapi
