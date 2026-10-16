// Fetch Standard §5 API objects. Wave-0 stubs (w0-webapi-browser): objects hold their state without the Fetch
// validation rules; fetch() rejects. Owner: webapi-fetch-xhr.
#include "webapi/fetch/fetch.h"

#include "dom/execution_context.h"
#include "encoding/encoding.h"

namespace web::webapi {

namespace {
std::string lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return s;
}
RefPtr<Promise> rejectTypeError(const String& message) {
  PromiseRejection r;
  r.kind = ExceptionState::Kind::TypeError;
  r.message = message;
  return Promise::rejected(std::move(r));
}
}  // namespace

RefPtr<Headers> Headers::create(dom::ExecutionContext&, const std::optional<Init>& init, ExceptionState& es) {
  auto headers = makeRef<Headers>();
  if (init)
    for (const auto& [name, value] : *init) headers->append(name, value, es);
  return headers;
}
RefPtr<Headers> Headers::create(Guard guard, const loader::HttpHeaders& list) {
  auto headers = makeRef<Headers>();
  headers->list_ = list;
  headers->guard_ = guard;
  return headers;
}
bool Headers::validate(const std::string&, const std::string&, ExceptionState&) const { return true; }
void Headers::append(const std::string& name, const std::string& value, ExceptionState&) { list_.append(lower(name), value); }
void Headers::remove(const std::string& name, ExceptionState&) { list_.remove(lower(name)); }
std::optional<std::string> Headers::get(const std::string& name, ExceptionState&) const { return list_.get(lower(name)); }
std::vector<std::string> Headers::getSetCookie() const { return list_.getAll("set-cookie"); }
bool Headers::has(const std::string& name, ExceptionState&) const { return list_.has(lower(name)); }
void Headers::set(const std::string& name, const std::string& value, ExceptionState&) { list_.set(lower(name), value); }
std::vector<std::pair<std::string, std::string>> Headers::sortedAndCombined() const { return list_.list; }
size_t Headers::pairCount() const { return list_.list.size(); }
std::pair<std::string, std::string> Headers::pairAt(size_t i) const {
  return i < list_.list.size() ? list_.list[i] : std::pair<std::string, std::string>();
}

Bytes BodyBuffer::bytes() const {
  if (const auto* b = std::get_if<Bytes>(&source)) return *b;
  if (const auto* blob = std::get_if<RefPtr<Blob>>(&source); blob && *blob && (*blob)->data())
    return (*blob)->data()->bytes();
  return Bytes();
}
RefPtr<Promise> BodyBuffer::consume(dom::ExecutionContext&, BodyConsumeType type) {
  if (used) return rejectTypeError("body stream already read");
  used = true;
  if (type == BodyConsumeType::Text) return Promise::resolved(PromiseValue(encoding::utf8Decode(bytes())));
  return Promise::resolved(PromiseValue(bytes()));
}
BodyBuffer BodyBuffer::tee(dom::ExecutionContext&) { return *this; }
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
  } else if (const auto* stream = std::get_if<RefPtr<ReadableStream>>(&init)) {
    body.source = *stream;
  }
  return body;
}

Request::~Request() = default;
RefPtr<Request> Request::create(dom::ExecutionContext& context, const RequestInfo& input, const RequestInit& init,
                                ExceptionState& es) {
  RefPtr<Request> request = adoptRef(new Request());
  if (const auto* s = std::get_if<String>(&input)) {
    request->request_.url = url::URL::parse(s->toWellFormed().view(), &context.baseURL());
    if (!request->request_.url.isValid()) {
      es.throwTypeError(String("Failed to construct 'Request': Invalid URL"));
      return nullptr;
    }
  } else if (const auto* r = std::get_if<RefPtr<Request>>(&input); r && *r) {
    request->request_ = (*r)->request_;
  }
  if (init.method) request->request_.method = *init.method;
  if (init.body) request->body_ = extractBody(*init.body);
  request->headers_ = Headers::create(Headers::Guard::Request, request->request_.headers);
  return request;
}
String Request::referrer() const { return String("about:client"); }
RefPtr<Request> Request::clone(dom::ExecutionContext&, ExceptionState&) {
  RefPtr<Request> copy = adoptRef(new Request());
  copy->request_ = request_;
  copy->headers_ = Headers::create(headers_->guard(), headers_->list());
  copy->body_ = body_;
  return copy;
}

Response::~Response() = default;
RefPtr<Response> Response::create(dom::ExecutionContext&, const std::optional<BodyInit>& body, const ResponseInit& init,
                                  ExceptionState&) {
  RefPtr<Response> response = adoptRef(new Response());
  response->status_ = init.status;
  response->statusText_ = init.statusText;
  response->headers_ = Headers::create(Headers::Guard::Response, loader::HttpHeaders());
  if (body) response->body_ = extractBody(*body);
  return response;
}
RefPtr<Response> Response::error(dom::ExecutionContext&) {
  RefPtr<Response> response = adoptRef(new Response());
  response->type_ = ResponseType::Error;
  response->status_ = 0;
  response->headers_ = Headers::create(Headers::Guard::Immutable, loader::HttpHeaders());
  return response;
}
RefPtr<Response> Response::redirect(dom::ExecutionContext& context, const String&, unsigned short status,
                                    ExceptionState& es) {
  RefPtr<Response> response = create(context, std::nullopt, ResponseInit(), es);
  response->status_ = status;
  return response;
}
RefPtr<Response> Response::json(dom::ExecutionContext& context, const String& serializedJson, const ResponseInit& init,
                                ExceptionState& es) {
  return create(context, BodyInit(serializedJson), init, es);
}
RefPtr<Response> Response::fromResource(dom::ExecutionContext&, const loader::ResourceResponse& r, Bytes body,
                                        ResponseType type) {
  RefPtr<Response> response = adoptRef(new Response());
  response->type_ = type;
  response->urlList_.push_back(r.url);
  response->status_ = static_cast<unsigned short>(r.status ? r.status : 200);
  response->headers_ = Headers::create(Headers::Guard::Immutable, r.headers);
  response->body_.source = std::move(body);
  return response;
}
String Response::url() const { return urlList_.empty() ? String::emptyString() : String::fromUtf8(urlList_.back().serialize(true)); }
RefPtr<Response> Response::clone(dom::ExecutionContext&, ExceptionState&) {
  RefPtr<Response> copy = adoptRef(new Response());
  copy->type_ = type_;
  copy->urlList_ = urlList_;
  copy->status_ = status_;
  copy->headers_ = Headers::create(headers_->guard(), headers_->list());
  copy->body_ = body_;
  return copy;
}

RefPtr<Promise> fetch(dom::ExecutionContext&, const RequestInfo&, const RequestInit&, ExceptionState&) {
  return rejectTypeError("Failed to fetch");
}
bool sendBeacon(dom::ExecutionContext&, const String&, const std::optional<BodyInit>&, ExceptionState&) { return false; }

}  // namespace web::webapi
