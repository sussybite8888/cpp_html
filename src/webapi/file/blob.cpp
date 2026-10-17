// File API. Wave-0 stubs (w0-webapi-browser): parts are concatenated (no line-ending conversion or type
// normalization), slice() copies the clamped range, readers settle immediately, FileReader never reads.
// Owner: webapi-url-encoding-file.
#include "webapi/file/blob.h"

#include <algorithm>

#include "encoding/encoding.h"
#include "webapi/streams/streams.h"

namespace web::webapi {

Blob::~Blob() = default;

Bytes Blob::flatten(const std::vector<BlobPart>& parts, EndingType) {
  Bytes out;
  for (const BlobPart& part : parts) {
    if (const auto* s = std::get_if<String>(&part)) {
      std::string utf8 = encoding::utf8Encode(s->view());
      out.insert(out.end(), utf8.begin(), utf8.end());
    } else if (const auto* b = std::get_if<Bytes>(&part)) {
      out.insert(out.end(), b->begin(), b->end());
    } else if (const auto* blob = std::get_if<RefPtr<Blob>>(&part); blob && *blob && (*blob)->data()) {
      out.insert(out.end(), (*blob)->data()->bytes().begin(), (*blob)->data()->bytes().end());
    }
  }
  return out;
}

RefPtr<Blob> Blob::create(dom::ExecutionContext&, const std::vector<BlobPart>& parts, const BlobPropertyBag& options,
                          ExceptionState&) {
  return adoptRef(new Blob(SharedBuffer::create(flatten(parts, options.endings)), options.type));
}
RefPtr<Blob> Blob::create(RefPtr<SharedBuffer> bytes, const String& type) {
  return adoptRef(new Blob(bytes ? std::move(bytes) : SharedBuffer::create(Bytes()), type));
}

// File API §3.3.1: negative offsets count from the end; the range is clamped to [0, size].
RefPtr<Blob> Blob::slice(std::optional<int64_t> start, std::optional<int64_t> end,
                         const std::optional<String>& contentType) const {
  int64_t size = static_cast<int64_t>(this->size());
  auto clamp = [size](int64_t v) { return v < 0 ? std::max<int64_t>(size + v, 0) : std::min(v, size); };
  int64_t from = start ? clamp(*start) : 0, to = std::max(from, end ? clamp(*end) : size);
  Bytes bytes(data_->bytes().begin() + from, data_->bytes().begin() + to);
  return adoptRef(new Blob(SharedBuffer::create(std::move(bytes)), contentType.value_or(String::emptyString())));
}

RefPtr<ReadableStream> Blob::stream(dom::ExecutionContext&) { return nullptr; }
RefPtr<Promise> Blob::text(dom::ExecutionContext&) {
  return Promise::resolved(PromiseValue(encoding::utf8Decode(data_ ? data_->span() : ByteSpan())));
}
RefPtr<Promise> Blob::arrayBuffer(dom::ExecutionContext&) { return Promise::resolved(PromiseValue(data_ ? data_->bytes() : Bytes())); }
RefPtr<Promise> Blob::bytes(dom::ExecutionContext&) { return Promise::resolved(PromiseValue(data_ ? data_->bytes() : Bytes())); }

RefPtr<File> File::create(dom::ExecutionContext&, const std::vector<BlobPart>& bits, const String& fileName,
                          const FilePropertyBag& options, ExceptionState&) {
  return adoptRef(new File(SharedBuffer::create(flatten(bits, options.endings)), options.type, fileName,
                           options.lastModified.value_or(0)));
}
RefPtr<File> File::create(RefPtr<SharedBuffer> bytes, const String& name, const String& type, int64_t lastModified) {
  return adoptRef(new File(bytes ? std::move(bytes) : SharedBuffer::create(Bytes()), type, name, lastModified));
}

RefPtr<FileReader> FileReader::create(dom::ExecutionContext& context, ExceptionState&) { return adoptRef(new FileReader(context)); }
FileReader::~FileReader() = default;
void FileReader::readAsArrayBuffer(Blob&, ExceptionState&) {}
void FileReader::readAsBinaryString(Blob&, ExceptionState&) {}
void FileReader::readAsText(Blob&, const std::optional<String>&, ExceptionState&) {}
void FileReader::readAsDataURL(Blob&, ExceptionState&) {}
void FileReader::abort() {}

}  // namespace web::webapi
