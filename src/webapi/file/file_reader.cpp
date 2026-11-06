// File API §6 FileReader: asynchronous reads of Blob bytes with the spec's event sequence. Owner:
// webapi-url-encoding-file.
#include <algorithm>

#include "base/event_loop.h"
#include "dom/events/ui_events.h"
#include "dom/execution_context.h"
#include "encoding/encoding.h"
#include "webapi/file/blob.h"

#if CPP_HTML_ENABLE_JS
#include "js/exceptions.h"
#endif

namespace web::webapi {

namespace {
constexpr size_t kLoadStart = static_cast<size_t>(-1);

const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64(ByteSpan in) {
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  for (size_t i = 0; i < in.size(); i += 3) {
    uint32_t n = static_cast<uint32_t>(in[i]) << 16;
    if (i + 1 < in.size()) n |= static_cast<uint32_t>(in[i + 1]) << 8;
    if (i + 2 < in.size()) n |= in[i + 2];
    out.push_back(kBase64[(n >> 18) & 63]);
    out.push_back(kBase64[(n >> 12) & 63]);
    out.push_back(i + 1 < in.size() ? kBase64[(n >> 6) & 63] : '=');
    out.push_back(i + 2 < in.size() ? kBase64[n & 63] : '=');
  }
  return out;
}

// The "charset" parameter of a MIME type string, lowercased and unquoted; empty when absent.
std::string charsetOf(const String& mimeType) {
  std::string t = mimeType.toUtf8();
  size_t at = t.find("charset=");
  if (at == std::string::npos) return std::string();
  size_t from = at + 8, to = t.find(';', from);
  std::string value = t.substr(from, to == std::string::npos ? std::string::npos : to - from);
  if (!value.empty() && value.front() == '"') value.erase(0, 1);
  if (!value.empty() && value.back() == '"') value.pop_back();
  return value;
}
}  // namespace

FileReader::FileReader(dom::ExecutionContext& context) : context_(&context) {}
FileReader::~FileReader() = default;

RefPtr<FileReader> FileReader::create(dom::ExecutionContext& context, ExceptionState&) {
  return adoptRef(new FileReader(context));
}

std::optional<std::variant<String, Bytes>> FileReader::result() const { return result_; }
#if CPP_HTML_ENABLE_JS
RefPtr<js::DOMException> FileReader::error() const { return error_; }
#endif

// §6.2 "readAsX" methods: "If fr's state is loading, throw an InvalidStateError DOMException"; otherwise the
// state becomes loading and the read is queued as a task on the file reading task source.
void FileReader::start(Blob& blob, Kind kind, const std::optional<String>& encoding, ExceptionState& es) {
  if (readyState_ == ReadyState::Loading) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "Failed to execute 'readAs' on 'FileReader': The object is already busy reading Blobs.");
    return;
  }
  readyState_ = ReadyState::Loading;
  result_.reset();
#if CPP_HTML_ENABLE_JS
  error_ = nullptr;
#endif
  source_ = blob.data() ? blob.data() : SharedBuffer::create(Bytes());
  sourceType_ = blob.type();
  encodingLabel_ = encoding ? *encoding : String();
  kind_ = kind;
  uint64_t generation = ++generation_;
  RefPtr<FileReader> self(this);
  context_->eventLoop().postTask(TaskSource::Networking, [self, generation] { self->step(generation, kLoadStart); },
                                 &context_->taskGroup());
}
void FileReader::readAsArrayBuffer(Blob& blob, ExceptionState& es) { start(blob, Kind::ArrayBuffer, std::nullopt, es); }
void FileReader::readAsBinaryString(Blob& blob, ExceptionState& es) { start(blob, Kind::BinaryString, std::nullopt, es); }
void FileReader::readAsText(Blob& blob, const std::optional<String>& encoding, ExceptionState& es) {
  start(blob, Kind::Text, encoding, es);
}
void FileReader::readAsDataURL(Blob& blob, ExceptionState& es) { start(blob, Kind::DataURL, std::nullopt, es); }

void FileReader::fire(const char* type, bool lengthComputable, double loaded, double total) {
  dom::ProgressEvent::Init init;
  init.lengthComputable = lengthComputable;
  init.loaded = loaded;
  init.total = total;
  RefPtr<dom::ProgressEvent> event = dom::ProgressEvent::create(AtomicString(type), init);
  dispatchEvent(*event);
}

// One task of the read of §6.2 step 8: loadstart first, then one `progress` event per chunk, then the completion
// (`finish`). A task of an aborted or restarted read (stale generation) does nothing.
void FileReader::step(uint64_t generation, size_t offset) {
  if (generation != generation_ || readyState_ != ReadyState::Loading) return;
  size_t total = source_ ? source_->size() : 0;
  size_t next = 0;
  if (offset == kLoadStart) {
    fire("loadstart", true, 0, static_cast<double>(total));
    next = 0;
  } else if (offset < total) {
    next = std::min(offset + kChunkBytes, total);
    fire("progress", true, static_cast<double>(next), static_cast<double>(total));
  } else {
    finish(generation);
    return;
  }
  if (generation != generation_) return;  // a listener called abort() or started another read
  RefPtr<FileReader> self(this);
  context_->eventLoop().postTask(TaskSource::Networking, [self, generation, next] { self->step(generation, next); },
                                 &context_->taskGroup());
}

// §6.2 step 8.5-8.9 "Set fr's readyState to done, fr's result to the converted bytes; fire load; unless
// readyState is loading again, fire loadend."
void FileReader::finish(uint64_t generation) {
  ByteSpan bytes = source_ ? source_->span() : ByteSpan();
  double total = static_cast<double>(bytes.size());
  switch (kind_) {
    case Kind::ArrayBuffer:
      result_ = Bytes(bytes.begin(), bytes.end());
      break;
    case Kind::BinaryString: {  // §6.3.2: each byte is one code unit
      StringBuilder b;
      for (uint8_t byte : bytes) b.append(static_cast<char16_t>(byte));
      result_ = b.releaseString();
      break;
    }
    case Kind::Text: {  // §6.3.3 "package data": the label, else the blob's charset, else UTF-8, then BOM sniffing
      std::optional<encoding::EncodingId> id;
      if (!encodingLabel_.isNull()) id = encoding::encodingForLabel(encodingLabel_.view());
      if (!id) {
        std::string charset = charsetOf(sourceType_);
        if (!charset.empty()) id = encoding::encodingForLabel(std::string_view(charset));
      }
      result_ = encoding::decode(bytes, id.value_or(encoding::EncodingId::Utf8));
      break;
    }
    case Kind::DataURL: {  // §6.3.4: data:<type>;base64,<data>; an empty type is application/octet-stream (Chrome)
      std::string type = sourceType_.toUtf8();
      result_ = String::fromUtf8("data:" + (type.empty() ? std::string("application/octet-stream") : type) + ";base64," +
                                 base64(bytes));
      break;
    }
  }
  source_ = nullptr;
  readyState_ = ReadyState::Done;
  fire("load", true, total, total);
  if (generation == generation_ && readyState_ != ReadyState::Loading) fire("loadend", true, total, total);
}

// §6.2 abort(): EMPTY or DONE only clears the result; LOADING terminates the read, then fires abort and loadend.
void FileReader::abort() {
  if (readyState_ != ReadyState::Loading) {
    result_.reset();
    return;
  }
  ++generation_;
  readyState_ = ReadyState::Done;
  result_.reset();
  source_ = nullptr;
  fire("abort", false);
  if (readyState_ != ReadyState::Loading) fire("loadend", false);
}

dom::EventListener* FileReader::attributeEventHandler(const AtomicString& type) {
  for (auto& [name, listener] : handlers_)
    if (name == type) return listener.get();
  return nullptr;
}
void FileReader::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  for (auto it = handlers_.begin(); it != handlers_.end(); ++it) {
    if (it->first != type) continue;
    removeEventListener(type, *it->second, false);
    handlers_.erase(it);
    break;
  }
  if (!listener) return;
  handlers_.emplace_back(type, listener);
  addEventListener(type, listener, false);
}

}  // namespace web::webapi
