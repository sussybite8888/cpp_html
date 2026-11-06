// Fetch Standard §5.5 Response. Owner: webapi-fetch-xhr.
#include "dom/execution_context.h"
#include "encoding/encoding.h"
#include "webapi/fetch/fetch.h"

namespace web::webapi {

namespace {

// Fetch §2.2: a reason-phrase is HTAB, SP, VCHAR or obs-text.
bool isReasonPhrase(const std::string& s) {
  for (unsigned char c : s)
    if (!(c == 0x09 || (c >= 0x20 && c <= 0x7E) || c >= 0x80)) return false;
  return true;
}

// Fetch §2.2.3 "null body status".
bool isNullBodyStatus(unsigned short status) { return status == 101 || status == 103 || status == 204 || status == 205 || status == 304; }

}  // namespace

Response::~Response() = default;

RefPtr<Response> Response::create(dom::ExecutionContext& context, const std::optional<BodyInit>& body, const ResponseInit& init,
                                  ExceptionState& es) {
  // 1-2. status in [200, 599] (RangeError) and a reason-phrase statusText (TypeError).
  if (init.status < 200 || init.status > 599) {
    es.throwRangeError(String::fromUtf8("Failed to construct 'Response': The status provided (" + std::to_string(init.status) +
                                        ") is outside the range [200, 599]."));
    return nullptr;
  }
  if (!isReasonPhrase(init.statusText)) {
    es.throwTypeError(String("Failed to construct 'Response': Invalid statusText"));
    return nullptr;
  }
  RefPtr<Response> response = adoptRef(new Response());
  response->context_.set(&context);
  response->type_ = ResponseType::Default;
  response->status_ = init.status;
  response->statusText_ = init.statusText;
  response->headers_ = Headers::create(Headers::Guard::Response, loader::HttpHeaders());
  if (init.headers) {
    response->headers_->fill(*init.headers, es);
    if (es.hadException()) return nullptr;
  }
  // 3. A body (other than null) with a null-body status is a TypeError; else it is extracted and its type becomes
  //    the Content-Type when none was given.
  if (body && !std::holds_alternative<std::monostate>(*body)) {
    if (isNullBodyStatus(init.status)) {
      es.throwTypeError(String("Failed to construct 'Response': Response with null body status cannot have body"));
      return nullptr;
    }
    String type;
    response->body_ = extractBody(*body, &type, &es);
    if (es.hadException()) return nullptr;
    if (!type.isNull() && !type.isEmpty() && !response->headers_->list().has("content-type"))
      response->headers_->append("content-type", type.toUtf8(), es);
  }
  return es.hadException() ? nullptr : response;
}

// Fetch §5.5 error(): a network error response with immutable headers.
RefPtr<Response> Response::error(dom::ExecutionContext& context) {
  RefPtr<Response> response = adoptRef(new Response());
  response->context_.set(&context);
  response->type_ = ResponseType::Error;
  response->status_ = 0;
  response->headers_ = Headers::create(Headers::Guard::Immutable, loader::HttpHeaders());
  return response;
}

// Fetch §5.5 redirect(url, status): the URL is parsed against the API base URL (TypeError), the status must be a
// redirect status (RangeError); the Location header carries the serialization.
RefPtr<Response> Response::redirect(dom::ExecutionContext& context, const String& u, unsigned short status,
                                    ExceptionState& es) {
  url::URL parsed = url::URL::parse(u.toWellFormed().view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwTypeError(String::fromUtf8("Invalid URL: " + u.toUtf8()));
    return nullptr;
  }
  if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) {
    es.throwRangeError(String::fromUtf8("Invalid status code " + std::to_string(status)));
    return nullptr;
  }
  RefPtr<Response> response = adoptRef(new Response());
  response->context_.set(&context);
  response->status_ = status;
  loader::HttpHeaders headers;
  headers.append("location", parsed.serialize());
  response->headers_ = Headers::create(Headers::Guard::Immutable, headers);
  return response;
}

// Fetch §5.5 Response.json(data, init): the serialized JSON is the body, application/json the default type.
RefPtr<Response> Response::json(dom::ExecutionContext& context, const String& serializedJson, const ResponseInit& init,
                                ExceptionState& es) {
  if (serializedJson.isNull()) {  // JSON.stringify(data) was undefined (a function, symbol or undefined)
    es.throwTypeError(String("Failed to execute 'json' on 'Response': The data is not JSON serializable"));
    return nullptr;
  }
  std::string utf8 = encoding::utf8Encode(serializedJson.view());
  RefPtr<Response> response = create(context, std::nullopt, init, es);
  if (!response) return nullptr;
  if (isNullBodyStatus(init.status)) {
    es.throwTypeError(String("Failed to construct 'Response': Response with null body status cannot have body"));
    return nullptr;
  }
  response->body_.source = Bytes(utf8.begin(), utf8.end());
  if (!response->headers_->list().has("content-type")) response->headers_->append("content-type", "application/json", es);
  return response;
}

// A response produced by a fetch (Fetch §4.1 main fetch + §3.1.4 filtered responses). The caller has already applied
// the header filter that goes with `type`; an opaque type empties status, status text, headers and body, an
// opaque-redirect additionally keeps the URL.
RefPtr<Response> Response::fromResource(dom::ExecutionContext& context, const loader::ResourceResponse& r, Bytes body, ResponseType type) {
  RefPtr<Response> response = adoptRef(new Response());
  response->context_.set(&context);
  response->type_ = type;
  if (type != ResponseType::Opaque) {
    response->urlList_ = r.redirectChain;
    response->urlList_.push_back(r.url);
  }
  response->redirected_ = r.wasRedirected && type != ResponseType::Opaque && type != ResponseType::OpaqueRedirect;
  if (type == ResponseType::Opaque || type == ResponseType::OpaqueRedirect) {
    response->status_ = 0;
    response->headers_ = Headers::create(Headers::Guard::Immutable, loader::HttpHeaders());
    return response;
  }
  response->status_ = static_cast<unsigned short>(r.status ? r.status : 200);
  response->statusText_ = r.status ? r.statusText : (r.statusText.empty() ? "OK" : r.statusText);
  response->headers_ = Headers::create(Headers::Guard::Immutable, r.headers);
  bool nullBody = isNullBodyStatus(response->status_);
  if (!nullBody) response->body_.source = std::move(body);
  return response;
}

// Fetch §3.1.4: the URL list's last entry without its fragment; empty when the list is.
String Response::url() const {
  return urlList_.empty() ? String::emptyString() : String::fromUtf8(urlList_.back().serialize(true));
}

// Fetch §5.5 clone(): a used or locked body is a TypeError.
RefPtr<Response> Response::clone(ExceptionState& es) {
  dom::ExecutionContext* ctx = context_.get();
  if (!ctx) {
    es.throwTypeError(String("Cannot clone a Response whose execution context is gone"));
    return nullptr;
  }
  dom::ExecutionContext& context = *ctx;
  if (body_.used || (body_.isStream() && std::get<RefPtr<ReadableStream>>(body_.source)->locked())) {
    es.throwTypeError(String("Response body is already used"));
    return nullptr;
  }
  RefPtr<Response> copy = adoptRef(new Response());
  copy->context_.set(ctx);
  copy->type_ = type_;
  copy->urlList_ = urlList_;
  copy->redirected_ = redirected_;
  copy->status_ = status_;
  copy->statusText_ = statusText_;
  copy->headers_ = Headers::create(headers_->guard(), headers_->list());
  copy->body_ = body_.tee(context);
  return copy;
}

RefPtr<Promise> Response::consume(BodyConsumeType type) {
  body_.contentType = String::fromUtf8(headers_->list().get("content-type").value_or(""));
  dom::ExecutionContext* ctx = context_.get();
  if (!ctx) return detachedRejection();
  return body_.consume(*ctx, type);
}

}  // namespace web::webapi
