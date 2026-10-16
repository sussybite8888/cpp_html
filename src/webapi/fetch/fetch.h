// Fetch Standard §5 API (Headers, Request, Response, fetch()) and Beacon (navigator.sendBeacon), over
// loader::ResourceFetcher. Includes the BodyBuffer contract of docs/design/webapi.md §1.1.
// Owner after wave 0: webapi-fetch-xhr.
//
// Wave 0: Headers is real (guards, forbidden names, sorted-and-combined iteration); Request/Response hold their
// state and bodies; fetch() rejects with a TypeError ("Failed to fetch") until webapi-fetch-xhr lands.
#pragma once

#include "dom/abort_controller.h"
#include "loader/resource_loader.h"
#include "url/url.h"
#include "webapi/file/blob.h"
#include "webapi/formdata/form_data.h"
#include "webapi/streams/streams.h"
#include "webapi/url/dom_url.h"

namespace web::webapi {

// Fetch §5.1 Headers with its guard.
class Headers final : public RefCounted<Headers>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class Guard : uint8_t { None, Immutable, Request, RequestNoCors, Response };
  using Init = std::vector<std::pair<std::string, std::string>>;  // sequence or record, ByteStrings
  static RefPtr<Headers> create(dom::ExecutionContext&, const std::optional<Init>& init, ExceptionState&);
  static RefPtr<Headers> create(Guard guard, const loader::HttpHeaders& list);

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

 private:
  bool validate(const std::string& name, const std::string& value, ExceptionState&) const;
  std::vector<std::pair<std::string, std::string>> sortedAndCombined() const;
  Guard guard_ = Guard::None;
  loader::HttpHeaders list_;
};

// docs/design/webapi.md §1.1: the Body mixin storage shared by Request and Response.
enum class BodyConsumeType : uint8_t { Text, Json, ArrayBuffer, Blob, FormData, Bytes };
class BodyBuffer {
 public:
  std::variant<std::monostate, Bytes, RefPtr<Blob>, RefPtr<FormData>, RefPtr<ReadableStream>> source;
  bool used = false;
  String contentType;
  // Fetch §5.4 "consume body": sets used; locks/reads the stream. TypeError when already used.
  RefPtr<Promise> consume(dom::ExecutionContext&, BodyConsumeType);
  // clone(): tees a stream source; other sources are shared (they are immutable).
  BodyBuffer tee(dom::ExecutionContext&);
  // The body getter (lazy ReadableStream for non-stream sources).
  RefPtr<ReadableStream> stream(dom::ExecutionContext&);
  bool isNull() const { return std::holds_alternative<std::monostate>(source); }
  // The source as bytes when it is not a stream (Fetch §5 "extract a body").
  Bytes bytes() const;
};

// BodyInit after union resolution (Fetch §5.2): string, BufferSource, Blob, FormData, URLSearchParams or stream.
using BodyInit = std::variant<std::monostate, String, Bytes, RefPtr<Blob>, RefPtr<FormData>, RefPtr<URLSearchParams>,
                              RefPtr<ReadableStream>>;
// "extract a body": the BodyBuffer and its Content-Type ("text/plain;charset=UTF-8", multipart with boundary...).
BodyBuffer extractBody(const BodyInit& init);

enum class RequestDestination : uint8_t { Empty, Audio, Document, Embed, Font, Frame, IFrame, Image, Json, Manifest,
                                          Object, Report, Script, SharedWorker, Style, Track, Video, Worker, XSLT };
enum class RequestDuplex : uint8_t { Half };
enum class RequestPriority : uint8_t { High, Low, Auto };
struct RequestInit {
  std::optional<std::string> method;
  std::optional<Headers::Init> headers;
  std::optional<BodyInit> body;  // nullopt = not given; monostate = null
  std::optional<String> referrer;
  std::optional<loader::ReferrerPolicy> referrerPolicy;
  std::optional<loader::RequestMode> mode;
  std::optional<loader::CredentialsMode> credentials;
  std::optional<loader::CacheMode> cache;
  std::optional<loader::RedirectMode> redirect;
  std::optional<String> integrity;
  std::optional<bool> keepalive;
  std::optional<RefPtr<dom::AbortSignal>> signal;
  std::optional<RequestDuplex> duplex;
  std::optional<RequestPriority> priority;
};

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
  RefPtr<Request> clone(dom::ExecutionContext&, ExceptionState&);
  // Body mixin
  RefPtr<ReadableStream> body(dom::ExecutionContext& c) { return body_.isNull() ? nullptr : body_.stream(c); }
  bool bodyUsed() const { return body_.used; }
  RefPtr<Promise> arrayBuffer(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::ArrayBuffer); }
  RefPtr<Promise> blob(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Blob); }
  RefPtr<Promise> bytes(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Bytes); }
  RefPtr<Promise> formData(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::FormData); }
  RefPtr<Promise> json(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Json); }
  RefPtr<Promise> text(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Text); }

  const loader::ResourceRequest& resourceRequest() const { return request_; }
  BodyBuffer& bodyBuffer() { return body_; }

 private:
  Request() = default;
  loader::ResourceRequest request_;
  RequestDestination destination_ = RequestDestination::Empty;
  RefPtr<Headers> headers_;
  RefPtr<dom::AbortSignal> signal_;
  BodyBuffer body_;
};

enum class ResponseType : uint8_t { Basic, Cors, Default, Error, Opaque, OpaqueRedirect };
struct ResponseInit {
  unsigned short status = 200;
  std::string statusText;
  std::optional<Headers::Init> headers;
};

class Response final : public RefCounted<Response>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Response> create(dom::ExecutionContext&, const std::optional<BodyInit>& body, const ResponseInit&,
                                 ExceptionState&);
  static RefPtr<Response> error(dom::ExecutionContext&);
  static RefPtr<Response> redirect(dom::ExecutionContext&, const String& url, unsigned short status, ExceptionState&);
  // Response.json(data, init): `data` is serialized with JSON.stringify by the binding.
  static RefPtr<Response> json(dom::ExecutionContext&, const String& serializedJson, const ResponseInit&,
                               ExceptionState&);
  // From a loader response (fetch(), XHR responseType "document" etc.).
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
  RefPtr<Response> clone(dom::ExecutionContext&, ExceptionState&);
  // Body mixin; json() resolves through js::ScriptPromiseResolver::resolveWithJSON (JS_ParseJSON semantics).
  RefPtr<ReadableStream> body(dom::ExecutionContext& c) { return body_.isNull() ? nullptr : body_.stream(c); }
  bool bodyUsed() const { return body_.used; }
  RefPtr<Promise> arrayBuffer(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::ArrayBuffer); }
  RefPtr<Promise> blob(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Blob); }
  RefPtr<Promise> bytes(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Bytes); }
  RefPtr<Promise> formData(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::FormData); }
  RefPtr<Promise> json(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Json); }
  RefPtr<Promise> text(dom::ExecutionContext& c) { return body_.consume(c, BodyConsumeType::Text); }

  BodyBuffer& bodyBuffer() { return body_; }

 private:
  Response() = default;
  ResponseType type_ = ResponseType::Default;
  std::vector<url::URL> urlList_;
  bool redirected_ = false;
  unsigned short status_ = 200;
  std::string statusText_;
  RefPtr<Headers> headers_;
  BodyBuffer body_;
};

// WindowOrWorkerGlobalScope.fetch (Fetch §5.6): resolves with a Response or rejects with TypeError; never throws.
RefPtr<Promise> fetch(dom::ExecutionContext&, const RequestInfo& input, const RequestInit& init, ExceptionState&);
// Beacon §3.1 navigator.sendBeacon: a keepalive POST; false when the payload exceeds the 64 KiB quota.
bool sendBeacon(dom::ExecutionContext&, const String& url, const std::optional<BodyInit>& data, ExceptionState&);

}  // namespace web::webapi
