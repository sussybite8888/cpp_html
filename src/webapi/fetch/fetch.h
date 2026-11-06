// Fetch Standard §5 API (Headers, Request, Response, fetch()) and Beacon (navigator.sendBeacon), over
// loader::ResourceFetcher. Includes the BodyBuffer contract of docs/design/webapi.md §1.1.
// Owner: webapi-fetch-xhr.
//
// Streams seam: webapi-streams is not merged yet, so `Response.body` / `Request.body` are null
// (kBodyStreamsAvailable) and a ReadableStream request body rejects fetch() with a TypeError. Everything else
// (text, json, arrayBuffer, blob, bytes, formData, clone, sendBeacon) works over BodyBuffer's byte sources.
#pragma once

#include "dom/abort_controller.h"
#include "dom/execution_context.h"
#include "loader/resource_loader.h"
#include "url/url.h"
#include "webapi/file/blob.h"
#include "webapi/formdata/form_data.h"
#include "webapi/streams/streams.h"
#include "webapi/url/dom_url.h"

namespace web::webapi {

// Flip when webapi-streams lands: Request/Response.body then return BodyBuffer::stream() instead of null.
inline constexpr bool kBodyStreamsAvailable = false;

// IDL `HeadersInit`: (sequence<sequence<ByteString>> or record<ByteString, ByteString>), in IDL order.
using HeadersInit = std::variant<std::vector<std::vector<std::string>>, std::vector<std::pair<String, std::string>>>;

// Fetch §5.2 Headers with its guard.
class Headers final : public RefCounted<Headers>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Guard : uint8_t { None, Immutable, Request, RequestNoCors, Response };
  using Init = std::vector<std::pair<std::string, std::string>>;  // an already flattened list of ByteStrings
  static RefPtr<Headers> create(dom::ExecutionContext&, const std::optional<HeadersInit>& init, ExceptionState&);
  static RefPtr<Headers> create(Guard guard, const loader::HttpHeaders& list);
  // §5.2 "fill" with a HeadersInit / an already flattened list: each pair goes through append().
  void fill(const HeadersInit& init, ExceptionState&);
  void fill(const Init& init, ExceptionState&);

  void append(const std::string& name, const std::string& value, ExceptionState&);
  void remove(const std::string& name, ExceptionState&);  // IDL delete()
  std::optional<std::string> get(const std::string& name, ExceptionState&) const;
  std::vector<std::string> getSetCookie() const;
  bool has(const std::string& name, ExceptionState&) const;
  void set(const std::string& name, const std::string& value, ExceptionState&);
  // pair iterable over the "sort and combine" list (Fetch §2.2.2), re-read on every next() (js.md §5).
  size_t pairCount() const;
  std::pair<std::string, std::string> pairAt(size_t index) const;

  Guard guard() const { return guard_; }
  void setGuard(Guard g) { guard_ = g; }
  const loader::HttpHeaders& list() const { return list_; }
  // Engine-internal mutators that bypass guard and validation (the request's own header list).
  loader::HttpHeaders& mutableList() { ++version_; return list_; }

  // Fetch §2.2 predicates, shared with XHR.
  static bool isValidName(const std::string&);  // an HTTP token
  static bool isValidValue(const std::string&);  // no NUL, CR or LF (after normalization)
  static std::string normalizeValue(const std::string&);  // strips leading/trailing HTTP whitespace
  static bool isForbiddenRequestHeader(const std::string& lowerName, const std::string& value);
  static bool isForbiddenResponseHeaderName(const std::string& lowerName);
  static bool isNoCorsSafelisted(const std::string& lowerName, const std::string& value);

 private:
  bool validate(const std::string& name, const std::string& value, ExceptionState&) const;
  // Applies the guard (§5.2 "append a header" steps 3-5); true when the header may be written.
  bool guardAllows(const std::string& lowerName, const std::string& value, ExceptionState&) const;
  const std::vector<std::pair<std::string, std::string>>& sortedAndCombined() const;
  Guard guard_ = Guard::None;
  loader::HttpHeaders list_;
  uint64_t version_ = 1;
  mutable uint64_t cachedVersion_ = 0;
  mutable std::vector<std::pair<std::string, std::string>> cached_;
};

// docs/design/webapi.md §1.1: the Body mixin storage shared by Request and Response.
enum class BodyConsumeType : uint8_t { Text, Json, ArrayBuffer, Blob, FormData, Bytes };
class BodyBuffer {
 public:
  std::variant<std::monostate, Bytes, RefPtr<Blob>, RefPtr<FormData>, RefPtr<ReadableStream>> source;
  bool used = false;
  String contentType;  // the Content-Type header value the owner read just before consume(); blob() / formData() use it
  // Fetch §5.4 "consume body": sets used; locks/reads the stream. TypeError when already used.
  RefPtr<Promise> consume(dom::ExecutionContext&, BodyConsumeType);
  // clone(): tees a stream source; other sources are shared (they are immutable).
  BodyBuffer tee(dom::ExecutionContext&);
  // The body getter (lazy ReadableStream for non-stream sources).
  RefPtr<ReadableStream> stream(dom::ExecutionContext&);
  bool isNull() const { return std::holds_alternative<std::monostate>(source); }
  bool isStream() const { return std::holds_alternative<RefPtr<ReadableStream>>(source); }
  // The source as bytes when it is not a stream (Fetch §5 "extract a body"). FormData sources are encoded.
  Bytes bytes() const;
  // The same bytes as a shared buffer (no copy for Blob sources).
  RefPtr<SharedBuffer> sharedBytes() const;
  size_t length() const;

 private:
  mutable RefPtr<ReadableStream> lazyStream_;
};

// BodyInit after union resolution (Fetch §5.2): string, BufferSource, Blob, FormData, URLSearchParams or stream.
using BodyInit = std::variant<std::monostate, String, Bytes, RefPtr<Blob>, RefPtr<FormData>, RefPtr<URLSearchParams>,
                              RefPtr<ReadableStream>>;
// "extract a body" (Fetch §5 / §6.2): the BodyBuffer and its Content-Type ("text/plain;charset=UTF-8", multipart
// with boundary...) in `contentType` (null String = none). A stream that is locked is a TypeError.
BodyBuffer extractBody(const BodyInit& init, String* contentType = nullptr, ExceptionState* es = nullptr);

enum class RequestDestination : uint8_t { Empty, Audio, Audioworklet, Document, Embed, Font, Frame, IFrame, Image, Json,
                                          Manifest, Object, Paintworklet, Report, Script, SharedWorker, Style, Text,
                                          Track, Video, Worker, XSLT };
enum class RequestDuplex : uint8_t { Half };
enum class RequestPriority : uint8_t { High, Low, Auto };
struct RequestInit {
  std::optional<std::string> method;
  std::optional<HeadersInit> headers;
  std::optional<BodyInit> body;  // nullopt = not given; monostate = null
  std::optional<String> referrer;
  std::optional<loader::ReferrerPolicy> referrerPolicy;
  std::optional<loader::RequestMode> mode;
  std::optional<loader::CredentialsMode> credentials;
  std::optional<loader::CacheMode> cache;
  std::optional<loader::RedirectMode> redirect;
  std::optional<String> integrity;
  std::optional<bool> keepalive;
  std::optional<RefPtr<dom::AbortSignal>> signal;  // a null RefPtr is an explicit null
  std::optional<RequestDuplex> duplex;
  std::optional<RequestPriority> priority;
  bool windowGiven = false;    // `window` was present (it can only be null)
  bool windowNonNull = false;  // `window` was given and is not null: a TypeError (§5.4 step 6)
  // §5.4 step 12: "If init is not empty": any member present.
  bool isEmpty() const;
};

// A non-owning reference to the creating context that clears itself when the context is destroyed (a retired
// iframe's document is freed while script can still hold its Request / Response objects). get() is null then, and
// every use must cope: reject, throw, or fall back on data captured at construction.
class ContextHandle final : public dom::ContextDestroyedObserver {
 public:
  ContextHandle() = default;
  ContextHandle(const ContextHandle&) = delete;
  ContextHandle& operator=(const ContextHandle&) = delete;
  ~ContextHandle() override { set(nullptr); }
  void set(dom::ExecutionContext* context) {
    if (context_) context_->removeContextDestroyedObserver(this);
    context_ = context && !context->isContextDestroyed() ? context : nullptr;
    if (context_) context_->addContextDestroyedObserver(this);
  }
  dom::ExecutionContext* get() const { return context_; }
  void contextDestroyed(dom::ExecutionContext&) override { context_ = nullptr; }

 private:
  dom::ExecutionContext* context_ = nullptr;
};

// What a body read answers when the creating context is gone.
inline RefPtr<Promise> detachedRejection() {
  PromiseRejection r;
  r.kind = ExceptionState::Kind::TypeError;
  r.message = String("The execution context of this body is no longer available");
  return Promise::rejected(std::move(r));
}

class Request;
using RequestInfo = std::variant<RefPtr<Request>, String>;

class Request final : public RefCounted<Request>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Request> create(dom::ExecutionContext&, const RequestInfo& input, const RequestInit&, ExceptionState&);
  ~Request() override;
  String method() const { return String::fromUtf8(request_.method); }
  String url() const { return String::fromUtf8(request_.url.serialize()); }
  Headers& headers() { return *headers_; }  // [SameObject]
  RequestDestination destination() const { return destination_; }
  String referrer() const;
  loader::ReferrerPolicy referrerPolicy() const { return request_.referrerPolicy; }
  loader::RequestMode mode() const { return request_.mode; }
  loader::CredentialsMode credentials() const { return request_.credentials; }
  loader::CacheMode cache() const { return request_.cache; }
  loader::RedirectMode redirect() const { return request_.redirect; }
  String integrity() const { return String::fromUtf8(request_.integrity); }
  bool keepalive() const { return request_.keepalive; }
  bool isReloadNavigation() const { return false; }
  bool isHistoryNavigation() const { return false; }
  dom::AbortSignal* signal() const { return signal_.get(); }  // [SameObject]
  RequestDuplex duplex() const { return RequestDuplex::Half; }
  RefPtr<Request> clone(ExceptionState&);
  // Body mixin. body() is null until webapi-streams lands (kBodyStreamsAvailable).
  RefPtr<ReadableStream> body() { return kBodyStreamsAvailable && !body_.isNull() && context_.get() ? body_.stream(*context_.get()) : nullptr; }
  bool bodyUsed() const { return body_.used; }
  RefPtr<Promise> arrayBuffer() { return consume(BodyConsumeType::ArrayBuffer); }
  RefPtr<Promise> blob() { return consume(BodyConsumeType::Blob); }
  RefPtr<Promise> bytes() { return consume(BodyConsumeType::Bytes); }
  RefPtr<Promise> formData() { return consume(BodyConsumeType::FormData); }
  RefPtr<Promise> json() { return consume(BodyConsumeType::Json); }
  RefPtr<Promise> text() { return consume(BodyConsumeType::Text); }

  // The loader request with the current header list and body (what fetch() sends).
  const loader::ResourceRequest& resourceRequest();
  BodyBuffer& bodyBuffer() { return body_; }
  const String& referrerString() const { return referrer_; }

 private:
  Request() = default;
  RefPtr<Promise> consume(BodyConsumeType);
  ContextHandle context_;  // the creating context (workers and windows alike); null once it is destroyed
  url::URL clientURL_;     // the creating context's URL, for referrer "client"
  loader::ResourceRequest request_;
  RequestDestination destination_ = RequestDestination::Empty;
  RefPtr<Headers> headers_;
  RefPtr<dom::AbortSignal> signal_;
  BodyBuffer body_;
  String referrer_ = String("about:client");  // "about:client" (client), "" (no-referrer) or a URL
};

enum class ResponseType : uint8_t { Basic, Cors, Default, Error, Opaque, OpaqueRedirect };
struct ResponseInit {
  unsigned short status = 200;
  std::string statusText;
  std::optional<HeadersInit> headers;
};

class Response final : public RefCounted<Response>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // §5.5 constructor (status range, statusText token, null-body statuses, Content-Type default).
  static RefPtr<Response> create(dom::ExecutionContext&, const std::optional<BodyInit>& body, const ResponseInit&,
                                 ExceptionState&);
  static RefPtr<Response> error(dom::ExecutionContext&);
  static RefPtr<Response> redirect(dom::ExecutionContext&, const String& url, unsigned short status, ExceptionState&);
  // Response.json(data, init): `serializedJson` is JSON.stringify(data), computed by the binding (TypeError when
  // that is undefined).
  static RefPtr<Response> json(dom::ExecutionContext&, const String& serializedJson, const ResponseInit&,
                               ExceptionState&);
  // From a loader response (fetch(), XHR responseType "document" etc.). `urlList` is the redirect chain plus the
  // final URL; an opaque type empties status, headers and body (Fetch §3.1.4 filtered responses).
  static RefPtr<Response> fromResource(dom::ExecutionContext&, const loader::ResourceResponse&, Bytes body,
                                       ResponseType type);
  ~Response() override;

  ResponseType type() const { return type_; }
  String url() const;
  bool redirected() const { return redirected_; }
  unsigned short status() const { return status_; }
  bool ok() const { return status_ >= 200 && status_ <= 299; }
  String statusText() const { return String::fromUtf8(statusText_); }
  Headers& headers() { return *headers_; }
  RefPtr<Response> clone(ExceptionState&);
  // Body mixin; json() resolves through js::ScriptPromiseResolver::resolveWithJSON (JS_ParseJSON semantics).
  RefPtr<ReadableStream> body() { return kBodyStreamsAvailable && !body_.isNull() && context_.get() ? body_.stream(*context_.get()) : nullptr; }
  bool bodyUsed() const { return body_.used; }
  RefPtr<Promise> arrayBuffer() { return consume(BodyConsumeType::ArrayBuffer); }
  RefPtr<Promise> blob() { return consume(BodyConsumeType::Blob); }
  RefPtr<Promise> bytes() { return consume(BodyConsumeType::Bytes); }
  RefPtr<Promise> formData() { return consume(BodyConsumeType::FormData); }
  RefPtr<Promise> json() { return consume(BodyConsumeType::Json); }
  RefPtr<Promise> text() { return consume(BodyConsumeType::Text); }

  BodyBuffer& bodyBuffer() { return body_; }

 private:
  Response() = default;
  RefPtr<Promise> consume(BodyConsumeType);
  ContextHandle context_;  // null once the creating context is destroyed
  ResponseType type_ = ResponseType::Default;
  std::vector<url::URL> urlList_;
  bool redirected_ = false;
  unsigned short status_ = 200;
  std::string statusText_;
  RefPtr<Headers> headers_;
  BodyBuffer body_;
};

// WindowOrWorkerGlobalScope.fetch (Fetch §5.6): resolves with a Response or rejects with TypeError; never throws.
// `pin`, when set, is called once with the pending promise and returns a counted root (the bindings pass the bridged
// JS promise): fetch holds it until the promise settles or the context goes away, so a GC while the load is in flight
// cannot free the promise and its reactions (webapi.md "pending activity": fetch until the response promise settles).
using PromisePinner = std::function<JSValueSlot(Promise&)>;
RefPtr<Promise> fetch(dom::ExecutionContext&, const RequestInfo& input, const RequestInit& init, ExceptionState&,
                      const PromisePinner& pin = nullptr);
// Beacon §3.1 navigator.sendBeacon: a keepalive POST; false when the payload exceeds the 64 KiB quota.
bool sendBeacon(dom::ExecutionContext&, const String& url, const std::optional<BodyInit>& data, ExceptionState&);

// Shared helpers (xhr uses them).
// "Serialize a MIME type" of the parse of a Content-Type header value, lowercase; empty String when it fails to parse.
String serializedMimeType(const std::string& contentTypeHeader);
// Fetch §3.1.4 "CORS-exposed header-name list" / filtered response: the CORS-exposed headers of a response whose request origin differs.
bool isCrossOriginResponse(const loader::ResourceRequest&, const loader::ResourceResponse&);
// The MIME-sniffing-free media type of a Blob / body for `Content-Type: multipart/form-data` parsing.
RefPtr<FormData> parseFormDataBody(ByteSpan body, const std::string& contentType);

}  // namespace web::webapi
