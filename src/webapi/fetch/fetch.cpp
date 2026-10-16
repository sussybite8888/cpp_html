// Fetch Standard §5 API objects. Owner after wave 0: webapi-fetch-xhr.
#include "webapi/fetch/fetch.h"

#include <algorithm>
#include <cstring>

#include "dom/execution_context.h"
#include "encoding/encoding.h"

namespace web::webapi {

namespace {

std::string lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return s;
}

// Fetch §2.2.2: a header name is a token; a value has no NUL/CR/LF and no leading/trailing whitespace once
// normalized (we normalize before checking, as "append" does).
bool isTokenChar(unsigned char c) {
  return c > 0x20 && c < 0x7F && !std::strchr("\"(),/:;<=>?@[\\]{}", c);
}
bool isValidName(const std::string& n) { return !n.empty() && std::all_of(n.begin(), n.end(), [](unsigned char c) { return isTokenChar(c); }); }
std::string normalizeValue(const std::string& v) {
  size_t b = v.find_first_not_of(" \t\r\n"), e = v.find_last_not_of(" \t\r\n");
  return b == std::string::npos ? std::string() : v.substr(b, e - b + 1);
}
bool isValidValue(const std::string& v) { return v.find_first_of(std::string("\0\r\n", 3)) == std::string::npos; }

// Fetch §2.2.2 forbidden request-header names (Chrome's list) and forbidden response-header names.
bool isForbiddenRequestHeader(const std::string& name) {
  static const char* const kNames[] = {"accept-charset", "accept-encoding", "access-control-request-headers",
                                       "access-control-request-method", "connection", "content-length", "cookie",
                                       "cookie2", "date", "dnt", "expect", "host", "keep-alive", "origin", "referer",
                                       "set-cookie", "te", "trailer", "transfer-encoding", "upgrade", "via"};
  std::string n = lower(name);
  for (const char* k : kNames)
    if (n == k) return true;
  return n.rfind("proxy-", 0) == 0 || n.rfind("sec-", 0) == 0;
}
bool isForbiddenResponseHeader(const std::string& name) {
  std::string n = lower(name);
  return n == "set-cookie" || n == "set-cookie2";
}

RefPtr<Promise> rejectTypeError(const String& message) {
  PromiseRejection r;
  r.kind = ExceptionState::Kind::TypeError;
  r.message = message;
  return Promise::rejected(std::move(r));
}

}  // namespace

// --- Headers -------------------------------------------------------------------------------------------------

RefPtr<Headers> Headers::create(dom::ExecutionContext&, const std::optional<Init>& init, ExceptionState& es) {
  auto headers = makeRef<Headers>();
  if (init)
    for (const auto& [name, value] : *init) {
      headers->append(name, value, es);
      if (es.hadException()) return nullptr;
    }
  return headers;
}

RefPtr<Headers> Headers::create(Guard guard, const loader::HttpHeaders& list) {
  auto headers = makeRef<Headers>();
  headers->list_ = list;
  headers->guard_ = guard;
  return headers;
}

bool Headers::validate(const std::string& name, const std::string& value, ExceptionState& es) const {
  if (!isValidName(name)) {
    es.throwTypeError(String("Invalid name"));
    return false;
  }
  if (!isValidValue(value)) {
    es.throwTypeError(String("Invalid value"));
    return false;
  }
  if (guard_ == Guard::Immutable) {
    es.throwTypeError(String("Headers are immutable"));
    return false;
  }
  return true;
}

// Fetch §5.1 "append": validate, then drop silently when forbidden for the guard.
void Headers::append(const std::string& name, const std::string& rawValue, ExceptionState& es) {
  std::string value = normalizeValue(rawValue);
  if (!validate(name, value, es)) return;
  if (guard_ == Guard::Request && isForbiddenRequestHeader(name)) return;
  if (guard_ == Guard::Response && isForbiddenResponseHeader(name)) return;
  list_.append(lower(name), value);
}

void Headers::remove(const std::string& name, ExceptionState& es) {
  if (!validate(name, std::string(), es)) return;
  if (guard_ == Guard::Request && isForbiddenRequestHeader(name)) return;
  list_.remove(lower(name));
}

std::optional<std::string> Headers::get(const std::string& name, ExceptionState& es) const {
  if (!isValidName(name)) {
    es.throwTypeError(String("Invalid name"));
    return std::nullopt;
  }
  return list_.get(lower(name));
}

std::vector<std::string> Headers::getSetCookie() const { return list_.getAll("set-cookie"); }

bool Headers::has(const std::string& name, ExceptionState& es) const {
  if (!isValidName(name)) {
    es.throwTypeError(String("Invalid name"));
    return false;
  }
  return list_.has(lower(name));
}

void Headers::set(const std::string& name, const std::string& rawValue, ExceptionState& es) {
  std::string value = normalizeValue(rawValue);
  if (!validate(name, value, es)) return;
  if (guard_ == Guard::Request && isForbiddenRequestHeader(name)) return;
  if (guard_ == Guard::Response && isForbiddenResponseHeader(name)) return;
  list_.set(lower(name), value);
}

// Fetch §2.2.2 "sort and combine": names lowercased and sorted; values combined with ", " except set-cookie.
std::vector<std::pair<std::string, std::string>> Headers::sortedAndCombined() const {
  std::vector<std::string> names;
  for (const auto& [n, v] : list_.list)
    if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
  std::sort(names.begin(), names.end());
  std::vector<std::pair<std::string, std::string>> out;
  for (const std::string& n : names) {
    if (n == "set-cookie") {
      for (const std::string& v : list_.getAll(n)) out.emplace_back(n, v);
    } else {
      out.emplace_back(n, list_.get(n).value_or(std::string()));
    }
  }
  return out;
}
size_t Headers::pairCount() const { return sortedAndCombined().size(); }
std::pair<std::string, std::string> Headers::pairAt(size_t index) const {
  auto all = sortedAndCombined();
  return index < all.size() ? all[index] : std::pair<std::string, std::string>();
}

// --- bodies --------------------------------------------------------------------------------------------------

Bytes BodyBuffer::bytes() const {
  if (const auto* b = std::get_if<Bytes>(&source)) return *b;
  if (const auto* blob = std::get_if<RefPtr<Blob>>(&source); blob && *blob && (*blob)->data())
    return (*blob)->data()->bytes();
  if (const auto* form = std::get_if<RefPtr<FormData>>(&source); form && *form) {
    std::string type;
    return encodeMultipart((*form)->entries(), type);
  }
  return Bytes();
}

// Fetch §5.4 "consume body" for in-memory sources; stream bodies are webapi-fetch-xhr's.
RefPtr<Promise> BodyBuffer::consume(dom::ExecutionContext& context, BodyConsumeType type) {
  if (used) return rejectTypeError("body stream already read");
  used = true;
  if (std::holds_alternative<RefPtr<ReadableStream>>(source)) return rejectTypeError("Failed to read the body stream");
  Bytes data = bytes();
  switch (type) {
    case BodyConsumeType::Text:
      return Promise::resolved(PromiseValue(encoding::utf8Decode(data)));
    case BodyConsumeType::Json: {
      std::optional<JsonValue> json = JsonValue::parse(std::string(data.begin(), data.end()));
      if (!json) {
        PromiseRejection r;
        r.kind = ExceptionState::Kind::SyntaxError;
        r.message = "Unexpected token in JSON";
        return Promise::rejected(std::move(r));
      }
      return Promise::resolved(PromiseValue(std::move(*json)));
    }
    case BodyConsumeType::ArrayBuffer:
    case BodyConsumeType::Bytes:
      return Promise::resolved(PromiseValue(std::move(data)));
    case BodyConsumeType::Blob: {
      RefPtr<Blob> blob = Blob::create(SharedBuffer::create(std::move(data)), contentType);
      return Promise::resolved(PromiseValue(WrappableRef::of(blob.get())));
    }
    case BodyConsumeType::FormData:
      break;
  }
  (void)context;
  return rejectTypeError("Failed to parse body as FormData.");
}

BodyBuffer BodyBuffer::tee(dom::ExecutionContext&) {
  BodyBuffer copy;
  copy.source = source;
  copy.contentType = contentType;
  return copy;
}

RefPtr<ReadableStream> BodyBuffer::stream(dom::ExecutionContext& context) {
  if (auto* s = std::get_if<RefPtr<ReadableStream>>(&source)) return *s;
  return ReadableStream::create(context, nullptr);
}

BodyBuffer extractBody(const BodyInit& init) {
  BodyBuffer body;
  if (const auto* s = std::get_if<String>(&init)) {
    std::string utf8 = encoding::utf8Encode(s->view());
    body.source = Bytes(utf8.begin(), utf8.end());
    body.contentType = "text/plain;charset=UTF-8";
  } else if (const auto* b = std::get_if<Bytes>(&init)) {
    body.source = *b;
  } else if (const auto* blob = std::get_if<RefPtr<Blob>>(&init)) {
    body.source = *blob;
    if (*blob && !(*blob)->type().isEmpty()) body.contentType = (*blob)->type();
  } else if (const auto* form = std::get_if<RefPtr<FormData>>(&init)) {
    std::string type;
    body.source = *form ? encodeMultipart((*form)->entries(), type) : Bytes();
    body.contentType = String::fromUtf8(type);
  } else if (const auto* params = std::get_if<RefPtr<URLSearchParams>>(&init)) {
    std::string utf8 = *params ? (*params)->toString().toUtf8() : std::string();
    body.source = Bytes(utf8.begin(), utf8.end());
    body.contentType = "application/x-www-form-urlencoded;charset=UTF-8";
  } else if (const auto* stream = std::get_if<RefPtr<ReadableStream>>(&init)) {
    body.source = *stream;
  }
  return body;
}

// --- Request -------------------------------------------------------------------------------------------------

Request::~Request() = default;

// Fetch §5.3 Request constructor, the subset that does not involve the network.
RefPtr<Request> Request::create(dom::ExecutionContext& context, const RequestInfo& input, const RequestInit& init,
                                ExceptionState& es) {
  RefPtr<Request> request = adoptRef(new Request());
  if (const auto* s = std::get_if<String>(&input)) {
    url::URL parsed = url::URL::parse(s->toWellFormed().view(), &context.baseURL());
    if (!parsed.isValid() || parsed.includesCredentials()) {
      es.throwTypeError(String("Failed to construct 'Request': Invalid URL"));
      return nullptr;
    }
    request->request_.url = parsed;
    request->request_.mode = loader::RequestMode::Cors;
  } else if (const auto* r = std::get_if<RefPtr<Request>>(&input); r && *r) {
    request->request_ = (*r)->request_;
    request->body_ = (*r)->body_.tee(context);
  }
  request->request_.origin = context.origin();
  if (init.method) {
    std::string m = *init.method;
    std::string upper = m;
    for (char& c : upper)
      if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (upper == "CONNECT" || upper == "TRACE" || upper == "TRACK") {
      es.throwTypeError(String("Failed to construct 'Request': '") + String::fromUtf8(m) + "' HTTP method is unsupported.");
      return nullptr;
    }
    // Fetch §2.2.1 "normalize a method": the six standard methods are uppercased.
    for (const char* k : {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"})
      if (upper == k) m = upper;
    request->request_.method = m;
  }
  if (init.mode) request->request_.mode = *init.mode;
  if (init.credentials) request->request_.credentials = *init.credentials;
  if (init.cache) request->request_.cache = *init.cache;
  if (init.redirect) request->request_.redirect = *init.redirect;
  if (init.referrerPolicy) request->request_.referrerPolicy = *init.referrerPolicy;
  if (init.integrity) request->request_.integrity = init.integrity->toUtf8();
  if (init.keepalive) request->request_.keepalive = *init.keepalive;
  if (init.signal) request->signal_ = *init.signal;
  request->headers_ = Headers::create(Headers::Guard::Request, request->request_.headers);
  if (init.headers) {
    request->headers_ = Headers::create(Headers::Guard::Request, loader::HttpHeaders());
    for (const auto& [n, v] : *init.headers) request->headers_->append(n, v, es);
    if (es.hadException()) return nullptr;
  }
  if (init.body && !std::holds_alternative<std::monostate>(*init.body)) {
    if (request->request_.method == "GET" || request->request_.method == "HEAD") {
      es.throwTypeError(String("Failed to construct 'Request': Request with GET/HEAD method cannot have body."));
      return nullptr;
    }
    request->body_ = extractBody(*init.body);
    ExceptionState ignored;
    if (!request->body_.contentType.isEmpty() && !request->headers_->has("content-type", ignored))
      request->headers_->append("content-type", request->body_.contentType.toUtf8(), ignored);
  }
  request->request_.headers = request->headers_->list();
  return request;
}

String Request::referrer() const {
  return request_.referrer.isValid() ? String::fromUtf8(request_.referrer.serialize()) : String("about:client");
}

RefPtr<Request> Request::clone(dom::ExecutionContext& context, ExceptionState& es) {
  if (body_.used) {
    es.throwTypeError(String("Failed to execute 'clone' on 'Request': Request body is already used"));
    return nullptr;
  }
  RefPtr<Request> copy = adoptRef(new Request());
  copy->request_ = request_;
  copy->destination_ = destination_;
  copy->headers_ = Headers::create(headers_->guard(), headers_->list());
  copy->signal_ = signal_;
  copy->body_ = body_.tee(context);
  return copy;
}

// --- Response ------------------------------------------------------------------------------------------------

Response::~Response() = default;

// Fetch §5.5 "initialize a response": status 200-599, reason-phrase token, null-body statuses.
RefPtr<Response> Response::create(dom::ExecutionContext&, const std::optional<BodyInit>& body, const ResponseInit& init,
                                  ExceptionState& es) {
  if (init.status < 200 || init.status > 599) {
    es.throwRangeError(String("Failed to construct 'Response': The status provided (") + String::number(int(init.status)) +
                       ") is outside the range [200, 599].");
    return nullptr;
  }
  RefPtr<Response> response = adoptRef(new Response());
  response->status_ = init.status;
  response->statusText_ = init.statusText;
  response->headers_ = Headers::create(Headers::Guard::Response, loader::HttpHeaders());
  if (init.headers)
    for (const auto& [n, v] : *init.headers) response->headers_->append(n, v, es);
  if (es.hadException()) return nullptr;
  if (body && !std::holds_alternative<std::monostate>(*body)) {
    if (init.status == 101 || init.status == 103 || init.status == 204 || init.status == 205 || init.status == 304) {
      es.throwTypeError(String("Failed to construct 'Response': Response with null body status cannot have body"));
      return nullptr;
    }
    response->body_ = extractBody(*body);
    ExceptionState ignored;
    if (!response->body_.contentType.isEmpty() && !response->headers_->has("content-type", ignored))
      response->headers_->append("content-type", response->body_.contentType.toUtf8(), ignored);
  }
  return response;
}

RefPtr<Response> Response::error(dom::ExecutionContext&) {
  RefPtr<Response> response = adoptRef(new Response());
  response->type_ = ResponseType::Error;
  response->status_ = 0;
  response->headers_ = Headers::create(Headers::Guard::Immutable, loader::HttpHeaders());
  return response;
}

RefPtr<Response> Response::redirect(dom::ExecutionContext& context, const String& u, unsigned short status,
                                    ExceptionState& es) {
  url::URL parsed = url::URL::parse(u.toWellFormed().view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwTypeError(String("Failed to execute 'redirect' on 'Response': Invalid URL"));
    return nullptr;
  }
  if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) {
    es.throwRangeError(String("Failed to execute 'redirect' on 'Response': Invalid status code"));
    return nullptr;
  }
  RefPtr<Response> response = adoptRef(new Response());
  response->status_ = status;
  loader::HttpHeaders list;
  list.set("location", parsed.serialize());
  response->headers_ = Headers::create(Headers::Guard::Immutable, list);
  return response;
}

RefPtr<Response> Response::json(dom::ExecutionContext& context, const String& serializedJson, const ResponseInit& init,
                                ExceptionState& es) {
  RefPtr<Response> response = create(context, BodyInit(serializedJson), init, es);
  if (!response) return nullptr;
  ExceptionState ignored;
  response->headers_->set("content-type", "application/json", ignored);
  return response;
}

RefPtr<Response> Response::fromResource(dom::ExecutionContext&, const loader::ResourceResponse& r, Bytes body,
                                        ResponseType type) {
  RefPtr<Response> response = adoptRef(new Response());
  response->type_ = type;
  response->urlList_ = r.redirectChain;
  response->urlList_.push_back(r.url);
  response->redirected_ = r.wasRedirected;
  response->status_ = static_cast<unsigned short>(r.status ? r.status : 200);
  response->statusText_ = r.statusText;
  response->headers_ = Headers::create(Headers::Guard::Immutable, r.headers);
  response->body_.source = std::move(body);
  return response;
}

String Response::url() const {
  return urlList_.empty() ? String::emptyString() : String::fromUtf8(urlList_.back().serialize(true));
}

RefPtr<Response> Response::clone(dom::ExecutionContext& context, ExceptionState& es) {
  if (body_.used) {
    es.throwTypeError(String("Failed to execute 'clone' on 'Response': Response body is already used"));
    return nullptr;
  }
  RefPtr<Response> copy = adoptRef(new Response());
  copy->type_ = type_;
  copy->urlList_ = urlList_;
  copy->redirected_ = redirected_;
  copy->status_ = status_;
  copy->statusText_ = statusText_;
  copy->headers_ = Headers::create(headers_->guard(), headers_->list());
  copy->body_ = body_.tee(context);
  return copy;
}

// --- fetch / sendBeacon (wave-0 stubs) --------------------------------------------------------------------

RefPtr<Promise> fetch(dom::ExecutionContext&, const RequestInfo&, const RequestInit&, ExceptionState&) {
  return rejectTypeError("Failed to fetch");
}

bool sendBeacon(dom::ExecutionContext&, const String&, const std::optional<BodyInit>&, ExceptionState&) {
  return false;
}

}  // namespace web::webapi
