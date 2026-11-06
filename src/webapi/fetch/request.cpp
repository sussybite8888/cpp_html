// Fetch Standard §5.4 Request. Owner: webapi-fetch-xhr.
#include "base/string_utils.h"
#include "dom/execution_context.h"
#include "loader/http/cors.h"
#include "loader/http/http_util.h"
#include "webapi/fetch/fetch.h"

namespace web::webapi {

namespace {

// Fetch §2.2.1 "normalize a method": the six well-known methods are byte-uppercased, others are kept as given.
std::string normalizeMethod(const std::string& method) {
  std::string up = toASCIIUpperString(method);
  for (const char* known : {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"})
    if (up == known) return up;
  return method;
}

bool isForbiddenMethod(const std::string& method) {
  std::string up = toASCIIUpperString(method);
  return up == "CONNECT" || up == "TRACE" || up == "TRACK";
}

loader::Priority priorityOf(RequestPriority p) {
  switch (p) {
    case RequestPriority::High: return loader::Priority::High;
    case RequestPriority::Low: return loader::Priority::Low;
    case RequestPriority::Auto: break;
  }
  return loader::Priority::Medium;
}

}  // namespace

bool RequestInit::isEmpty() const {
  return !(method || headers || body || referrer || referrerPolicy || mode || credentials || cache || redirect || integrity ||
           keepalive || signal || duplex || priority || windowGiven);
}

Request::~Request() = default;

// Fetch §5.4 "new Request(input, init)", numbered as in the standard.
RefPtr<Request> Request::create(dom::ExecutionContext& context, const RequestInfo& input, const RequestInit& init,
                                ExceptionState& es) {
  RefPtr<Request> request = adoptRef(new Request());
  request->context_.set(&context);
  request->clientURL_ = context.url();
  loader::ResourceRequest& r = request->request_;
  RefPtr<Request> inputRequest;
  RefPtr<dom::AbortSignal> signal;
  std::optional<loader::RequestMode> fallbackMode;
  r.type = loader::ResourceType::Fetch;
  r.origin = context.origin();
  r.credentials = loader::CredentialsMode::SameOrigin;
  r.mode = loader::RequestMode::Cors;
  r.cache = loader::CacheMode::Default;
  r.redirect = loader::RedirectMode::Follow;
  Headers::Guard guard = Headers::Guard::Request;
  if (const auto* s = std::get_if<String>(&input)) {
    // 5. A string input: parse against the relative-to settings object's API base URL; failure or embedded
    //    credentials are a TypeError.
    url::URL parsed = url::URL::parse(s->toWellFormed().view(), &context.baseURL());
    if (!parsed.isValid()) {
      es.throwTypeError(String::fromUtf8("Failed to construct 'Request': Failed to parse URL from " + s->toUtf8()));
      return nullptr;
    }
    if (parsed.includesCredentials()) {
      es.throwTypeError(String::fromUtf8("Failed to construct 'Request': Request cannot be constructed from a URL that includes credentials: " + s->toUtf8()));
      return nullptr;
    }
    r.url = parsed;
    r.method = "GET";
    request->headers_ = Headers::create(Headers::Guard::Request, loader::HttpHeaders());
    fallbackMode = loader::RequestMode::Cors;
  } else {
    inputRequest = std::get<RefPtr<Request>>(input);
    if (!inputRequest) {
      es.throwTypeError(String("Failed to construct 'Request': Invalid input"));
      return nullptr;
    }
    // 6. Another Request: its request is copied and its signal is followed.
    r = inputRequest->resourceRequest();
    r.origin = context.origin();
    request->destination_ = inputRequest->destination_;
    request->referrer_ = inputRequest->referrer_;
    request->headers_ = Headers::create(inputRequest->headers_->guard(), inputRequest->headers_->list());
    signal = RefPtr<dom::AbortSignal>(inputRequest->signal_);
    guard = inputRequest->headers_->guard();
  }
  // 12. A window that is not null is rejected.
  if (init.windowNonNull) {
    es.throwTypeError(String("Failed to construct 'Request': The window member must be null."));
    return nullptr;
  }
  // 13. A non-empty init resets a navigate-mode request and forgets the client referrer.
  if (!init.isEmpty()) {
    if (r.mode == loader::RequestMode::Navigate) r.mode = loader::RequestMode::SameOrigin;
    request->referrer_ = "about:client";
    r.referrerPolicy = loader::ReferrerPolicy::Default;
  }
  // 14. referrer.
  if (init.referrer) {
    if (init.referrer->isEmpty()) {
      request->referrer_ = String::emptyString();  // no-referrer
    } else {
      url::URL parsed = url::URL::parse(init.referrer->toWellFormed().view(), &context.baseURL());
      if (!parsed.isValid()) {
        es.throwTypeError(String::fromUtf8("Failed to construct 'Request': Invalid referrer URL: " + init.referrer->toUtf8()));
        return nullptr;
      }
      if ((parsed.scheme() == "about" && parsed.opaquePath() == "client") || parsed.origin() != context.origin())
        request->referrer_ = "about:client";  // a cross-origin referrer falls back to the client
      else
        request->referrer_ = String::fromUtf8(parsed.serialize());
    }
  }
  if (init.referrerPolicy) r.referrerPolicy = *init.referrerPolicy;
  // 16-17. mode: navigate is rejected.
  std::optional<loader::RequestMode> mode = init.mode ? init.mode : fallbackMode;
  if (mode && *mode == loader::RequestMode::Navigate) {
    es.throwTypeError(String("Failed to construct 'Request': Cannot construct a Request with a RequestInit whose mode member is set as 'navigate'."));
    return nullptr;
  }
  if (mode) r.mode = *mode;
  // 18-20. credentials, cache (only-if-cached needs same-origin), redirect, integrity, keepalive.
  if (init.credentials) r.credentials = *init.credentials;
  if (init.cache) r.cache = *init.cache;
  if (r.cache == loader::CacheMode::OnlyIfCached && r.mode != loader::RequestMode::SameOrigin) {
    es.throwTypeError(String("Failed to construct 'Request': 'only-if-cached' can be set only with 'same-origin' mode"));
    return nullptr;
  }
  if (init.redirect) r.redirect = *init.redirect;
  if (init.integrity) r.integrity = init.integrity->toUtf8();
  if (init.keepalive) r.keepalive = *init.keepalive;
  if (init.priority) r.priority = priorityOf(*init.priority);
  // 25. method: a token, not CONNECT / TRACE / TRACK, normalized.
  if (init.method) {
    if (!loader::isHttpToken(*init.method)) {
      es.throwTypeError(String::fromUtf8("Failed to construct 'Request': '" + *init.method + "' is not a valid HTTP method."));
      return nullptr;
    }
    if (isForbiddenMethod(*init.method)) {
      es.throwTypeError(String::fromUtf8("Failed to construct 'Request': '" + *init.method + "' HTTP method is unsupported."));
      return nullptr;
    }
    r.method = normalizeMethod(*init.method);
  }
  // 26. signal: init's, else the input's; this request's signal follows it.
  if (init.signal) signal = *init.signal;
  request->signal_ = signal ? dom::AbortSignal::any(context, {signal}) : dom::AbortSignal::create(context);
  // 29. no-cors: the method must be CORS-safelisted and the headers use the request-no-cors guard.
  if (r.mode == loader::RequestMode::NoCors) {
    if (!loader::isCorsSafelistedMethod(r.method)) {
      es.throwTypeError(String::fromUtf8("Failed to construct 'Request': '" + r.method + "' is unsupported in no-cors mode."));
      return nullptr;
    }
    guard = Headers::Guard::RequestNoCors;
  } else if (guard == Headers::Guard::RequestNoCors) {
    guard = Headers::Guard::Request;
  }
  // 30-32. headers: the init headers replace the list; otherwise the copied list is re-appended under the guard.
  {
    loader::HttpHeaders previous = request->headers_->list();
    request->headers_ = Headers::create(guard, loader::HttpHeaders());
    if (init.headers) {
      request->headers_->fill(*init.headers, es);
    } else if (!init.isEmpty() || guard == Headers::Guard::RequestNoCors) {
      for (const auto& [name, value] : previous.list) request->headers_->append(name, value, es);
    } else {
      request->headers_->mutableList() = previous;
    }
    if (es.hadException()) return nullptr;
  }
  // 33-34. A body on GET / HEAD is a TypeError.
  const bool hasInitBody = init.body && !std::holds_alternative<std::monostate>(*init.body);
  const bool hasInputBody = inputRequest && !inputRequest->body_.isNull();
  if ((hasInitBody || hasInputBody) && (r.method == "GET" || r.method == "HEAD")) {
    es.throwTypeError(String("Failed to construct 'Request': Request with GET/HEAD method cannot have body."));
    return nullptr;
  }
  // 35. initBody: extracted, with its Content-Type appended when the headers have none.
  if (hasInitBody) {
    String type;
    request->body_ = extractBody(*init.body, &type, &es);
    if (es.hadException()) return nullptr;
    if (!type.isNull() && !type.isEmpty() && !request->headers_->list().has("content-type")) request->headers_->append("content-type", type.toUtf8(), es);
    if (request->body_.isStream() && !init.duplex) {  // 36: a stream body needs duplex "half"
      es.throwTypeError(String("Failed to construct 'Request': The `duplex` member must be specified for a request with a streaming body"));
      return nullptr;
    }
  } else if (hasInputBody) {
    // 37-38. The input's body transfers to this request unless it is already used.
    if (inputRequest->body_.used) {
      es.throwTypeError(String("Failed to construct 'Request': Cannot construct a Request with a Request object that has already been used."));
      return nullptr;
    }
    request->body_ = inputRequest->body_;
    inputRequest->body_.used = true;
    request->body_.used = false;
  }
  return request;
}

String Request::referrer() const {
  if (referrer_.isEmpty()) return String::emptyString();  // no-referrer
  return referrer_;
}

// The loader request: current headers and body (GET / HEAD carry none), Content-Type, the referrer URL.
const loader::ResourceRequest& Request::resourceRequest() {
  request_.headers = headers_->list();
  // Fetch §5.4 step 14 stored the referrer as "client" (the document URL), "no-referrer" or a URL.
  if (referrer_ == "about:client")
    request_.referrer = clientURL_;
  else if (referrer_.isEmpty())
    request_.referrer = url::URL();
  else
    request_.referrer = url::URL::parse(referrer_.view());
  if (!body_.isNull() && !body_.isStream() && request_.method != "GET" && request_.method != "HEAD") {
    request_.body = body_.sharedBytes();
    request_.bodyContentType = request_.headers.get("content-type").value_or("");
  } else {
    request_.body = nullptr;
    request_.bodyContentType.clear();
  }
  return request_;
}

// Fetch §5.4 clone(): a used or locked body is a TypeError; the clone gets a copy of the request, a tee of the body
// and a signal that follows this one.
RefPtr<Request> Request::clone(ExceptionState& es) {
  dom::ExecutionContext* ctx = context_.get();
  if (!ctx) {
    es.throwTypeError(String("Cannot clone a Request whose execution context is gone"));
    return nullptr;
  }
  dom::ExecutionContext& context = *ctx;
  if (body_.used || (body_.isStream() && std::get<RefPtr<ReadableStream>>(body_.source)->locked())) {
    es.throwTypeError(String("Request body is already used"));
    return nullptr;
  }
  RefPtr<Request> copy = adoptRef(new Request());
  copy->context_.set(ctx);
  copy->clientURL_ = clientURL_;
  copy->request_ = resourceRequest();
  copy->destination_ = destination_;
  copy->referrer_ = referrer_;
  copy->headers_ = Headers::create(headers_->guard(), headers_->list());
  copy->body_ = body_.tee(context);
  copy->signal_ = dom::AbortSignal::any(context, {signal_});
  return copy;
}

RefPtr<Promise> Request::consume(BodyConsumeType type) {
  body_.contentType = String::fromUtf8(headers_->list().get("content-type").value_or(""));
  dom::ExecutionContext* ctx = context_.get();
  if (!ctx) return detachedRejection();
  return body_.consume(*ctx, type);
}

}  // namespace web::webapi
