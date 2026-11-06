// Fetch Standard §5.4 Body mixin: BodyBuffer (consume body, clone), "extract a body" and the FormData body parser.
// Owner: webapi-fetch-xhr.
#include <algorithm>

#include "base/string_utils.h"
#include "dom/execution_context.h"
#include "encoding/encoding.h"
#include "js/realm.h"
#include "loader/http/http_util.h"
#include "webapi/fetch/fetch.h"

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#endif

namespace web::webapi {

namespace {

RefPtr<Promise> rejectWith(ExceptionState::Kind kind, const String& message) {
  PromiseRejection r;
  r.kind = kind;
  r.message = message;
  return Promise::rejected(std::move(r));
}

// Settles `to` like `from` did.
void forward(Promise& from, const RefPtr<Promise>& to) {
  if (from.state() == Promise::State::Fulfilled)
    to->resolve(from.value());
  else
    to->reject(PromiseRejection(from.rejection()));
}

#if CPP_HTML_ENABLE_JS
// A Uint8Array over a copy of `bytes` in the realm of the running script (the bytes() body method).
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

// A native source over a byte buffer (Body.body for non-stream sources; used once streams exist).
class BytesSource final : public UnderlyingSource {
 public:
  explicit BytesSource(RefPtr<SharedBuffer> data) : data_(std::move(data)) {}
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

// Fetch §5.4 "package data" for JSON: JSON.parse of the UTF-8 decode, through the realm's JS_ParseJSON when scripts
// run; otherwise base/json (the tests that have no realm). The parse is synchronous and the promise is returned
// settled: a pending bridged promise is not rooted until its microtask runs, so a GC in between would lose it.
RefPtr<Promise> parseJson(dom::ExecutionContext& context, const Bytes& bytes) {
  String text = encoding::utf8Decode(bytes);
#if CPP_HTML_ENABLE_JS
  if (js::Realm* realm = js::Realm::forExecutionContext(context)) {
    JSContext* ctx = js::context(*realm);
    std::string utf8 = text.toUtf8();  // NUL-terminated, as JS_ParseJSON requires
    JSValue parsed = JS_ParseJSON(ctx, utf8.c_str(), utf8.size(), "<json>");
    if (JS_IsException(parsed)) {
      PromiseRejection r;  // the SyntaxError, as JSON.parse throws it
      r.kind = ExceptionState::Kind::JSException;
      js::adoptIntoSlot(r.reason, ctx, JS_GetException(ctx));
      return Promise::rejected(std::move(r));
    }
    JSValueSlot slot;
    js::adoptIntoSlot(slot, ctx, parsed);
    return Promise::resolved(PromiseValue(std::move(slot)));
  }
#else
  (void)context;
#endif
  std::string error;
  auto json = JsonValue::parse(text.toUtf8(), &error);
  if (!json) return rejectWith(ExceptionState::Kind::SyntaxError, String::fromUtf8("Unexpected token in JSON: " + error));
  return Promise::resolved(PromiseValue(std::move(*json)));
}

// Fetch §5.4 "package data": the bytes become the result of the requested type.
RefPtr<Promise> packageData(dom::ExecutionContext& context, Bytes bytes, BodyConsumeType type, const String& contentType) {
  switch (type) {
    case BodyConsumeType::Text:
      return Promise::resolved(PromiseValue(encoding::utf8Decode(bytes)));  // "UTF-8 decode": BOM removed
    case BodyConsumeType::Json:
      return parseJson(context, bytes);
    case BodyConsumeType::ArrayBuffer:
      return Promise::resolved(PromiseValue(std::move(bytes)));
    case BodyConsumeType::Bytes:
#if CPP_HTML_ENABLE_JS
      return Promise::resolved(uint8ArrayValue(bytes));
#else
      return Promise::resolved(PromiseValue(std::move(bytes)));
#endif
    case BodyConsumeType::Blob: {
      String mime = serializedMimeType(contentType.toUtf8());
      return Promise::resolved(PromiseValue(WrappableRef::of(Blob::create(SharedBuffer::create(std::move(bytes)), mime).get())));
    }
    case BodyConsumeType::FormData: {
      RefPtr<FormData> data = parseFormDataBody(bytes, contentType.toUtf8());
      if (!data) return rejectWith(ExceptionState::Kind::TypeError, String("Failed to fetch"));
      return Promise::resolved(PromiseValue(WrappableRef::of(data.get())));
    }
  }
  return Promise::resolved(PromiseValue());
}

}  // namespace

// --- MIME helpers -----------------------------------------------------------------------------------------------

// MIME Sniffing §4.7 "serialize a MIME type": essence plus ";name=value" for each parameter, a value that is empty
// or has a non-token code point being quoted. The input is "extracted" (Fetch "extract a MIME type").
String serializedMimeType(const std::string& contentTypeHeader) {
  auto mime = loader::extractMimeType(contentTypeHeader);
  if (!mime) return String::emptyString();
  std::string out = mime->essence();
  for (const auto& [name, value] : mime->parameters) {
    out += ";" + name + "=";
    bool token = !value.empty() && loader::isHttpToken(value);
    if (token) {
      out += value;
    } else {
      out += '"';
      for (char c : value) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
      }
      out += '"';
    }
  }
  return String::fromUtf8(out);
}

// Fetch §3.1.4: a response is CORS-tainted when any URL it passed through is not the request's origin.
bool isCrossOriginResponse(const loader::ResourceRequest& request, const loader::ResourceResponse& response) {
  if (request.origin.empty()) return false;
  if (response.url.isValid() && response.url.origin() != request.origin) return true;
  return std::any_of(response.redirectChain.begin(), response.redirectChain.end(),
                     [&](const url::URL& u) { return u.isValid() && u.origin() != request.origin; });
}

// --- FormData body parser ---------------------------------------------------------------------------------------

namespace {

// HTML §4.10.21.8 name/filename escaping in reverse: %22, %0D and %0A decode (Chrome also reads \" as a quote).
std::string unescapeDispositionValue(const std::string& in) {
  std::string out;
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] == '%' && i + 2 < in.size()) {
      std::string two = in.substr(i + 1, 2);
      if (two == "22") { out += '"'; i += 2; continue; }
      if (two == "0D" || two == "0d") { out += '\r'; i += 2; continue; }
      if (two == "0A" || two == "0a") { out += '\n'; i += 2; continue; }
    }
    if (in[i] == '\\' && i + 1 < in.size() && in[i + 1] == '"') { out += '"'; ++i; continue; }
    out += in[i];
  }
  return out;
}

// Parses `name="value"` / `name=token` parameters of a Content-Disposition header (case-insensitive names).
std::optional<std::string> dispositionParam(const std::string& header, const std::string& wanted) {
  size_t i = header.find(';');
  while (i != std::string::npos && i < header.size()) {
    ++i;
    while (i < header.size() && (header[i] == ' ' || header[i] == '\t')) ++i;
    size_t eq = header.find('=', i);
    if (eq == std::string::npos) return std::nullopt;
    std::string name = toASCIILowerString(stripASCIIWhitespace(header.substr(i, eq - i)));
    size_t v = eq + 1;
    std::string value;
    if (v < header.size() && header[v] == '"') {
      ++v;
      while (v < header.size() && header[v] != '"') {
        if (header[v] == '\\' && v + 1 < header.size() && header[v + 1] == '"') ++v;
        value += header[v++];
      }
      if (v < header.size()) ++v;
    } else {
      while (v < header.size() && header[v] != ';') value += header[v++];
      value = stripASCIIWhitespace(value);
    }
    if (name == wanted) return value;
    i = header.find(';', v);
  }
  return std::nullopt;
}

String decodeUtf8KeepingBom(ByteSpan bytes) {
  encoding::TextDecoder decoder(encoding::EncodingId::Utf8, encoding::TextDecoder::ErrorMode::Replacement, true);
  return decoder.decode(bytes);
}

}  // namespace

// Fetch §5.4 "package data" FormData and the "multipart/form-data parser" (RFC 7578): a lenient delimiter scan that
// skips any preamble, reads each part's headers and file-vs-string decision from `filename`, and stops at the closing
// delimiter. nullptr is the spec's failure (TypeError for formData()).
RefPtr<FormData> parseFormDataBody(ByteSpan body, const std::string& contentType) {
  auto mime = loader::extractMimeType(contentType);
  if (!mime) return nullptr;
  std::vector<FormData::Entry> entries;
  if (mime->essence() == "application/x-www-form-urlencoded") {
    for (auto& [name, value] : url::parseFormUrlEncoded(asStringView(body))) entries.push_back({name, FormDataEntryValue(value)});
    return FormData::create(std::move(entries));
  }
  if (mime->essence() != "multipart/form-data") return nullptr;
  auto boundary = mime->parameter("boundary");
  if (!boundary || boundary->empty()) return nullptr;
  std::string_view data = asStringView(body);
  const std::string delimiter = "--" + *boundary;
  size_t pos = data.find(delimiter);
  if (pos == std::string_view::npos) return nullptr;
  while (true) {
    pos += delimiter.size();
    if (data.substr(pos, 2) == "--") break;  // closing delimiter
    // transport padding then CRLF (a bare LF is tolerated)
    while (pos < data.size() && (data[pos] == ' ' || data[pos] == '\t')) ++pos;
    if (data.substr(pos, 2) == "\r\n") pos += 2;
    else if (pos < data.size() && data[pos] == '\n') ++pos;
    else return nullptr;
    // part headers up to the blank line
    std::string disposition, partType;
    while (true) {
      size_t eol = data.find("\r\n", pos);
      if (eol == std::string_view::npos) return nullptr;
      if (eol == pos) { pos += 2; break; }
      std::string_view line = data.substr(pos, eol - pos);
      pos = eol + 2;
      size_t colon = line.find(':');
      if (colon == std::string_view::npos) continue;
      std::string name = toASCIILowerString(std::string(line.substr(0, colon)));
      std::string value = stripASCIIWhitespace(std::string(line.substr(colon + 1)));
      if (name == "content-disposition") disposition = value;
      else if (name == "content-type") partType = value;
    }
    size_t end = data.find("\r\n" + delimiter, pos);
    if (end == std::string_view::npos) return nullptr;
    ByteSpan content = body.subspan(pos, end - pos);
    pos = end + 2;  // at the delimiter
    auto name = dispositionParam(disposition, "name");
    if (toASCIILowerString(disposition).rfind("form-data", 0) != 0 || !name) continue;  // parts without a name are skipped
    String entryName = decodeUtf8KeepingBom(asBytes(unescapeDispositionValue(*name)));
    if (auto filename = dispositionParam(disposition, "filename")) {
      String type = partType.empty() ? String::emptyString() : Blob::normalizeType(String::fromUtf8(partType));
      entries.push_back({entryName, FormDataEntryValue(File::create(SharedBuffer::create(content),
                                                                    decodeUtf8KeepingBom(asBytes(unescapeDispositionValue(*filename))),
                                                                    type, 0))});
    } else {
      entries.push_back({entryName, FormDataEntryValue(decodeUtf8KeepingBom(content))});
    }
  }
  return FormData::create(std::move(entries));
}

// --- BodyBuffer -------------------------------------------------------------------------------------------------

Bytes BodyBuffer::bytes() const {
  if (const auto* b = std::get_if<Bytes>(&source)) return *b;
  if (const auto* blob = std::get_if<RefPtr<Blob>>(&source); blob && *blob && (*blob)->data()) return (*blob)->data()->bytes();
  if (const auto* form = std::get_if<RefPtr<FormData>>(&source); form && *form) {
    std::string type;
    return encodeMultipart((*form)->entries(), type);
  }
  return Bytes();
}

RefPtr<SharedBuffer> BodyBuffer::sharedBytes() const {
  if (const auto* blob = std::get_if<RefPtr<Blob>>(&source); blob && *blob && (*blob)->data()) return (*blob)->data();
  return SharedBuffer::create(bytes());
}

size_t BodyBuffer::length() const {
  if (const auto* b = std::get_if<Bytes>(&source)) return b->size();
  if (const auto* blob = std::get_if<RefPtr<Blob>>(&source); blob && *blob) return static_cast<size_t>((*blob)->size());
  return bytes().size();
}

// Fetch §5.4 "consume body": a used body rejects with TypeError; a stream is read to the end (locked streams are
// unusable); the bytes then become the requested type by "package data". A null body consumes as the empty sequence.
RefPtr<Promise> BodyBuffer::consume(dom::ExecutionContext& context, BodyConsumeType type) {
  if (used) return rejectWith(ExceptionState::Kind::TypeError, String("body stream already read"));
  if (auto* s = std::get_if<RefPtr<ReadableStream>>(&source); s && *s) {
    if ((*s)->locked()) return rejectWith(ExceptionState::Kind::TypeError, String("body stream is locked"));
    used = true;
    RefPtr<Promise> read = (*s)->readAllBytes();
    RefPtr<Promise> result = Promise::create();
    dom::ExecutionContext* ctx = &context;
    String contentTypeCopy = contentType;
    read->then([read, result, ctx, type, contentTypeCopy](Promise& p) {
      if (p.state() != Promise::State::Fulfilled) return forward(p, result);
      const Bytes* bytes = std::get_if<Bytes>(&p.value());
      packageData(*ctx, bytes ? *bytes : Bytes(), type, contentTypeCopy)->then([result](Promise& q) { forward(q, result); });
    });
    return result;
  }
  used = true;
  return packageData(context, bytes(), type, contentType);
}

// clone() (Fetch §5.4 "clone a body"): byte sources are immutable and shared; a stream is tee'd, this body keeping
// the first branch.
BodyBuffer BodyBuffer::tee(dom::ExecutionContext&) {
  BodyBuffer copy = *this;
  if (auto* s = std::get_if<RefPtr<ReadableStream>>(&source); s && *s) {
    IgnoredExceptionState es;
    auto branches = (*s)->tee(es);
    if (branches.size() == 2) {
      source = branches[0];
      copy.source = branches[1];
    }
  }
  return copy;
}

// Body.body for a non-stream source: a byte stream over the immutable buffer (created once).
RefPtr<ReadableStream> BodyBuffer::stream(dom::ExecutionContext& context) {
  if (auto* s = std::get_if<RefPtr<ReadableStream>>(&source)) return *s;
  if (!lazyStream_) lazyStream_ = ReadableStream::create(context, adoptRef(new BytesSource(sharedBytes())));
  return lazyStream_;
}

// --- extract a body ---------------------------------------------------------------------------------------------

// Fetch §5.2 "extract a body": string -> UTF-8 + text/plain;charset=UTF-8; Blob -> its bytes and type; FormData ->
// multipart/form-data with a fresh boundary; URLSearchParams -> serialization + the urlencoded type; BufferSource ->
// a copy, no type; a stream must be neither locked nor disturbed.
BodyBuffer extractBody(const BodyInit& init, String* contentType, ExceptionState* es) {
  BodyBuffer body;
  String type;
  if (const auto* s = std::get_if<String>(&init)) {
    std::string utf8 = encoding::utf8Encode(s->view());
    body.source = Bytes(utf8.begin(), utf8.end());
    type = "text/plain;charset=UTF-8";
  } else if (const auto* b = std::get_if<Bytes>(&init)) {
    body.source = *b;
  } else if (const auto* blob = std::get_if<RefPtr<Blob>>(&init)) {
    if (*blob) {
      body.source = *blob;
      if (!(*blob)->type().isEmpty()) type = (*blob)->type();
    }
  } else if (const auto* form = std::get_if<RefPtr<FormData>>(&init)) {
    if (*form) {
      std::string multipartType;
      body.source = encodeMultipart((*form)->entries(), multipartType);
      type = String::fromUtf8(multipartType);
    }
  } else if (const auto* params = std::get_if<RefPtr<URLSearchParams>>(&init)) {
    if (*params) {
      std::string text = (*params)->toString().toUtf8();
      body.source = Bytes(text.begin(), text.end());
      type = "application/x-www-form-urlencoded;charset=UTF-8";
    }
  } else if (const auto* stream = std::get_if<RefPtr<ReadableStream>>(&init)) {
    if (*stream) {
      if ((*stream)->locked()) {
        if (es) es->throwTypeError(String("Response body object should not be disturbed or locked"));
        return BodyBuffer();
      }
      body.source = *stream;
    }
  }
  body.contentType = type;
  if (contentType) *contentType = type;
  return body;
}

}  // namespace web::webapi
