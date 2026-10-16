// File API. Owner after wave 0: webapi-url-encoding-file.
#include "webapi/file/blob.h"

#include <algorithm>

#include "base/time.h"
#include "encoding/encoding.h"

namespace web::webapi {

namespace {
// File API §3.1 "process blob parts" / "convert line endings to native" (macOS: LF).
void appendString(Bytes& out, const String& s, EndingType endings) {
  std::string utf8 = encoding::utf8Encode(s.view());
  if (endings == EndingType::Native) {
    for (size_t i = 0; i < utf8.size(); ++i) {
      if (utf8[i] == '\r') {
        out.push_back('\n');
        if (i + 1 < utf8.size() && utf8[i + 1] == '\n') ++i;
      } else {
        out.push_back(static_cast<uint8_t>(utf8[i]));
      }
    }
    return;
  }
  out.insert(out.end(), utf8.begin(), utf8.end());
}

// File API §3.1 step 3: a type with characters outside U+0020-U+007E becomes "", else ASCII-lowercased.
String normalizeType(const String& type) {
  for (char16_t c : type.view())
    if (c < 0x20 || c > 0x7E) return String::emptyString();
  return type.toLowerASCII();
}
}  // namespace

Blob::~Blob() = default;

Bytes Blob::flatten(const std::vector<BlobPart>& parts, EndingType endings) {
  Bytes out;
  for (const BlobPart& part : parts) {
    if (const auto* s = std::get_if<String>(&part))
      appendString(out, *s, endings);
    else if (const auto* b = std::get_if<Bytes>(&part))
      out.insert(out.end(), b->begin(), b->end());
    else if (const auto* blob = std::get_if<RefPtr<Blob>>(&part); blob && *blob && (*blob)->data())
      out.insert(out.end(), (*blob)->data()->bytes().begin(), (*blob)->data()->bytes().end());
  }
  return out;
}

RefPtr<Blob> Blob::create(dom::ExecutionContext&, const std::vector<BlobPart>& parts, const BlobPropertyBag& options,
                          ExceptionState&) {
  return adoptRef(new Blob(SharedBuffer::create(flatten(parts, options.endings)), normalizeType(options.type)));
}

RefPtr<Blob> Blob::create(RefPtr<SharedBuffer> bytes, const String& type) {
  return adoptRef(new Blob(bytes ? std::move(bytes) : SharedBuffer::create(Bytes()), normalizeType(type)));
}

// File API §3.3.1 slice method.
RefPtr<Blob> Blob::slice(std::optional<int64_t> start, std::optional<int64_t> end,
                         const std::optional<String>& contentType) const {
  int64_t size = static_cast<int64_t>(this->size());
  auto relative = [size](int64_t v) { return v < 0 ? std::max<int64_t>(size + v, 0) : std::min(v, size); };
  int64_t from = start ? relative(*start) : 0;
  int64_t to = end ? relative(*end) : size;
  int64_t span = std::max<int64_t>(to - from, 0);
  Bytes bytes;
  if (span > 0) bytes.assign(data_->bytes().begin() + from, data_->bytes().begin() + from + span);
  return adoptRef(new Blob(SharedBuffer::create(std::move(bytes)), contentType ? normalizeType(*contentType) : String::emptyString()));
}

RefPtr<ReadableStream> Blob::stream(dom::ExecutionContext&) { return nullptr; }  // webapi-streams supplies the source

RefPtr<Promise> Blob::text(dom::ExecutionContext&) {
  return Promise::resolved(PromiseValue(encoding::utf8Decode(data_ ? data_->span() : ByteSpan())));
}
RefPtr<Promise> Blob::arrayBuffer(dom::ExecutionContext&) {
  return Promise::resolved(PromiseValue(data_ ? data_->bytes() : Bytes()));
}
RefPtr<Promise> Blob::bytes(dom::ExecutionContext&) { return Promise::resolved(PromiseValue(data_ ? data_->bytes() : Bytes())); }

RefPtr<File> File::create(dom::ExecutionContext&, const std::vector<BlobPart>& bits, const String& fileName,
                          const FilePropertyBag& options, ExceptionState&) {
  int64_t modified = options.lastModified ? *options.lastModified : static_cast<int64_t>(wallClockNow());
  return adoptRef(new File(SharedBuffer::create(flatten(bits, options.endings)), normalizeType(options.type), fileName,
                           modified));
}

RefPtr<File> File::create(RefPtr<SharedBuffer> bytes, const String& name, const String& type, int64_t lastModified) {
  return adoptRef(new File(bytes ? std::move(bytes) : SharedBuffer::create(Bytes()), normalizeType(type), name,
                           lastModified));
}

// --- FileReader (wave-0 stub: reads never start) -----------------------------------------------------------

RefPtr<FileReader> FileReader::create(dom::ExecutionContext& context, ExceptionState&) {
  return adoptRef(new FileReader(context));
}
FileReader::~FileReader() = default;
void FileReader::readAsArrayBuffer(Blob&, ExceptionState&) {}
void FileReader::readAsBinaryString(Blob&, ExceptionState&) {}
void FileReader::readAsText(Blob&, const std::optional<String>&, ExceptionState&) {}
void FileReader::readAsDataURL(Blob&, ExceptionState&) {}
void FileReader::abort() {}

}  // namespace web::webapi
