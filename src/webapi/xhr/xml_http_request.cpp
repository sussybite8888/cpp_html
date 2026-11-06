// XMLHttpRequest Standard (https://xhr.spec.whatwg.org): the request state machine, events, response types and the
// synchronous mode, over loader::ResourceFetcher. Owner: webapi-fetch-xhr.
#include "webapi/xhr/xml_http_request.h"

#include <algorithm>

#include "base/event_loop.h"
#include "base/string_utils.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "encoding/encoding.h"
#include "html/parser/html_parser.h"
#include "html/serializer.h"
#include "html/xml/xml_parser.h"
#include "loader/http/cors.h"
#include "loader/http/http_util.h"

namespace web::webapi {

// --- XMLHttpRequestEventTarget ----------------------------------------------------------------------------------

dom::EventListener* XMLHttpRequestEventTarget::attributeEventHandler(const AtomicString& type) { return handlers_.get(type); }

// HTML §8.1.8.1: the first non-null value registers one listener that keeps its place in the listener list.
void XMLHttpRequestEventTarget::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  handlers_.set(this, type, std::move(listener));
}

void XMLHttpRequestEventTarget::traceJS(JSTracer& tracer) const {
  dom::EventTarget::traceJS(tracer);
  handlers_.trace(tracer);
}

// --- construction -----------------------------------------------------------------------------------------------

XMLHttpRequest::XMLHttpRequest(dom::ExecutionContext& context) : context_(&context), windowContext_(context.isWindowContext()), upload_(XMLHttpRequestUpload::create()) {
  context.addContextDestroyedObserver(this);
  observing_ = true;
}
XMLHttpRequest::~XMLHttpRequest() {
  if (resource_) resource_->removeClient(this);
  if (observing_ && context_) context_->removeContextDestroyedObserver(this);
}
RefPtr<XMLHttpRequest> XMLHttpRequest::create(dom::ExecutionContext& context, ExceptionState&) {
  return adoptRef(new XMLHttpRequest(context));
}

void XMLHttpRequest::contextDestroyed(dom::ExecutionContext&) {
  observing_ = false;
  terminateFetch();
  context_ = nullptr;  // the context is about to be freed (a retired iframe); open() and send() now throw
  sendFlag_ = false;
  RefPtr<XMLHttpRequest> keep = std::move(keepAlive_);
}

// XHR §3.6 (GC): an asynchronous request in flight with a relevant listener must not be collected. Held until the
// final event of the sequence has been dispatched (keepAlive_), not just while the send() flag is set: the DONE-state
// events (readystatechange, progress, load, loadend) run after the flag is unset and script in an earlier one could
// otherwise trigger a collection that drops the later listeners.
bool XMLHttpRequest::hasPendingActivity() const {
  if (!keepAlive_) return false;
  return hasAnyEventListeners() || upload_->hasAnyEventListeners();
}

void XMLHttpRequest::traceJS(JSTracer& tracer) const {
  XMLHttpRequestEventTarget::traceJS(tracer);
  responseObject_.trace(tracer);
}

// --- open -------------------------------------------------------------------------------------------------------

void XMLHttpRequest::open(const std::string& method, const String& u, ExceptionState& es) {
  open(method, u, true, std::nullopt, std::nullopt, es);
}

// XHR §4.5.1 open(method, url, async, username, password).
void XMLHttpRequest::open(const std::string& method, const String& u, bool async, const std::optional<String>& username,
                          const std::optional<String>& password, ExceptionState& es) {
  if (!context_ || context_->isContextDestroyed()) {  // XHR §4.5.1 step 1: a detached document cannot open requests
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The document is detached.");
    return;
  }
  // 1-3. method must be a token (SyntaxError); CONNECT, TRACE and TRACK are SecurityError; normalized.
  if (!loader::isHttpToken(method)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String::fromUtf8("'" + method + "' is not a valid HTTP method."));
    return;
  }
  std::string up = toASCIIUpperString(method);
  if (up == "CONNECT" || up == "TRACE" || up == "TRACK") {
    es.throwSecurityError(String::fromUtf8("'" + method + "' HTTP method is unsupported."));
    return;
  }
  std::string normalized = method;
  for (const char* known : {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"})
    if (up == known) normalized = up;
  // 4-6. Parse the URL against the API base URL (SyntaxError).
  url::URL parsed = url::URL::parse(u.toWellFormed().view(), &context_->baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String::fromUtf8("Invalid URL '" + u.toUtf8() + "'"));
    return;
  }
  // 7. A synchronous request in a window may not use a timeout or a response type (InvalidAccessError).
  if (!async && windowContext_ && (timeoutMs_ != 0 || responseType_ != XMLHttpRequestResponseType::Empty)) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError,
                         timeoutMs_ != 0 ? "Synchronous requests must not set a timeout."
                                         : "Synchronous requests from a document must not set a response type.");
    return;
  }
  // 8-9. Credentials given as arguments go into the URL.
  if (username && !username->isNull()) parsed.setUsername(username->view());
  if (password && !password->isNull()) parsed.setPassword(password->view());
  // 10-14. Terminate the old fetch, reset the request state and enter OPENED.
  terminateFetch();
  ++generation_;
  keepAlive_ = nullptr;  // the previous request's events are over
  method_ = normalized;
  url_ = parsed;
  async_ = async;
  sendFlag_ = false;
  uploadListenerFlag_ = uploadCompleteFlag_ = timedOutFlag_ = false;
  requestHeaders_ = loader::HttpHeaders();
  requestBody_ = nullptr;
  resetResponse();
  if (state_ != State::Opened) changeState(State::Opened);
}

// XHR §3.6 "response" reset: a network-error response (status 0, empty headers and body).
void XMLHttpRequest::resetResponse() {
  status_ = 0;
  statusText_.clear();
  response_ = loader::ResourceResponse();
  haveResponse_ = false;
  responseBody_.clear();
  receivedBytes_ = 0;
  lastProgressLoaded_ = -1;
  responseDocument_ = nullptr;
  responseDocumentParsed_ = false;
  responseObject_.clear();
}

void XMLHttpRequest::terminateFetch() {
  if (resource_) {
    RefPtr<loader::Resource> resource = std::move(resource_);
    resource->removeClient(this);
    if (resource->clientCount() == 0) resource->cancel();
  }
}

void XMLHttpRequest::changeState(State state, bool fire) {
  state_ = state;
  if (fire) dispatchSimpleEvent(AtomicString("readystatechange"));
}

void XMLHttpRequest::fireProgress(XMLHttpRequestEventTarget& target, const char* type, double loaded, double total) {
  dom::ProgressEvent::Init init;
  init.lengthComputable = total != 0;  // XHR §3.6 "fire a progress event": lengthComputable iff length is not 0
  init.loaded = loaded;
  init.total = total;
  RefPtr<dom::ProgressEvent> event = dom::ProgressEvent::create(AtomicString(type), init);
  target.dispatchEvent(*event);
}

// --- request configuration ----------------------------------------------------------------------------------------

// XHR §4.5.2 setRequestHeader(): only OPENED and not sent; token name and valid value (SyntaxError); forbidden
// headers are silently dropped; an existing header of the same name is combined with ", ".
void XMLHttpRequest::setRequestHeader(const std::string& name, const std::string& rawValue, ExceptionState& es) {
  if (state_ != State::Opened || sendFlag_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object's state must be OPENED.");
    return;
  }
  std::string value = Headers::normalizeValue(rawValue);
  if (!Headers::isValidName(name)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String::fromUtf8("'" + name + "' is not a valid HTTP header field name."));
    return;
  }
  if (!Headers::isValidValue(value)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String::fromUtf8("'" + value + "' is not a valid HTTP header field value."));
    return;
  }
  std::string lower = toASCIILowerString(name);
  if (Headers::isForbiddenRequestHeader(lower, value)) return;
  if (auto existing = requestHeaders_.get(lower))
    requestHeaders_.set(lower, *existing + ", " + value);
  else
    requestHeaders_.append(lower, value);
}

void XMLHttpRequest::setTimeout(unsigned long ms, ExceptionState& es) {
  if (windowContext_ && !async_ && state_ != State::Unsent) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, "Timeouts cannot be set for synchronous requests made from a document.");
    return;
  }
  timeoutMs_ = ms;
}

void XMLHttpRequest::setWithCredentials(bool v, ExceptionState& es) {
  if ((state_ != State::Unsent && state_ != State::Opened) || sendFlag_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The value may only be set if the object's state is UNSENT or OPENED.");
    return;
  }
  withCredentials_ = v;
}

void XMLHttpRequest::setResponseType(XMLHttpRequestResponseType type, ExceptionState& es) {
  if (state_ == State::Loading || state_ == State::Done) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The response type cannot be set if the object's state is LOADING or DONE.");
    return;
  }
  if (windowContext_ && !async_ && state_ != State::Unsent) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, "The response type cannot be changed for synchronous requests made from a document.");
    return;
  }
  responseType_ = type;
}

// XHR §4.6.6 overrideMimeType(): InvalidStateError while LOADING or DONE; an unparsable value becomes
// application/octet-stream; the charset parameter is kept.
void XMLHttpRequest::overrideMimeType(const String& mime, ExceptionState& es) {
  if (state_ == State::Loading || state_ == State::Done) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "MimeType cannot be overridden when the state is LOADING or DONE.");
    return;
  }
  auto parsed = loader::parseMimeType(mime.toUtf8());
  if (!parsed) {
    overrideMime_ = "application/octet-stream";
    overrideCharset_.clear();
    return;
  }
  overrideMime_ = parsed->essence();
  overrideCharset_ = parsed->parameter("charset").value_or("");
}

// --- send -------------------------------------------------------------------------------------------------------

loader::ResourceRequest XMLHttpRequest::buildRequest() const {
  loader::ResourceRequest r;
  r.url = url_;
  r.method = method_;
  r.headers = requestHeaders_;
  r.body = requestBody_;
  r.bodyContentType = requestHeaders_.get("content-type").value_or("");
  r.type = loader::ResourceType::XHR;
  r.mode = loader::RequestMode::Cors;  // XHR §4.5.6 send() step 11.3: "mode: cors"
  r.credentials = withCredentials_ ? loader::CredentialsMode::Include : loader::CredentialsMode::SameOrigin;
  r.redirect = loader::RedirectMode::Follow;
  r.cache = loader::CacheMode::Default;
  r.origin = context_->origin();
  r.referrer = context_->url();
  r.timeoutSeconds = static_cast<double>(timeoutMs_) / 1000.0;
  return r;
}

// XHR §4.5.6 send(body).
void XMLHttpRequest::send(const std::optional<XMLHttpRequestBodyVariant>& body, ExceptionState& es) {
  if (!context_ || context_->isContextDestroyed()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The document is detached.");
    return;
  }
  // 1-2. OPENED and not already sent.
  if (state_ != State::Opened || sendFlag_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object's state must be OPENED.");
    return;
  }
  // 3-4. GET and HEAD carry no body.
  std::string contentType;
  Bytes bytes;
  if (body && method_ != "GET" && method_ != "HEAD") {
    // XHR §4.5.6 send() step 4.2: for a Document or string body an author charset other than UTF-8 becomes UTF-8.
    if (std::holds_alternative<String>(*body) || std::holds_alternative<RefPtr<dom::Document>>(*body)) {
      if (auto author = requestHeaders_.get("content-type")) {
        if (auto mime = loader::parseMimeType(*author); mime && mime->parameter("charset") &&
            !equalIgnoringASCIICase(std::string_view(*mime->parameter("charset")), "utf-8")) {
          std::string essenceWithParams = mime->essence();
          for (const auto& [n, v] : mime->parameters) essenceWithParams += ";" + n + "=" + (n == "charset" ? "UTF-8" : v);
          requestHeaders_.set("content-type", essenceWithParams);
        }
      }
    }
    if (const auto* document = std::get_if<RefPtr<dom::Document>>(&*body)) {
      // "serialize": the XML serialization of an XML document, the HTML fragment serialization of an HTML one.
      ExceptionState inner;
      String text = (*document)->isXMLDocument() ? html::serializeXML(**document, false, inner) : html::serializeFragment(**document);
      if (inner.hadException()) {
        es.throwDOMException(DOMExceptionCode::InvalidStateError, "the document could not be serialized.");
        return;
      }
      std::string utf8 = encoding::utf8Encode(text.view());
      bytes.assign(utf8.begin(), utf8.end());
      contentType = (*document)->isXMLDocument() ? "application/xml;charset=UTF-8" : "text/html;charset=UTF-8";
    } else {
      BodyInit init;
      std::visit(
          [&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (!std::is_same_v<T, RefPtr<dom::Document>>) init = BodyInit(value);
          },
          *body);
      String type;
      BodyBuffer extracted = extractBody(init, &type, &es);
      if (es.hadException()) return;
      bytes = extracted.bytes();
      contentType = type.isNull() ? std::string() : type.toUtf8();
    }
    if (!contentType.empty() && !requestHeaders_.has("content-type")) requestHeaders_.append("content-type", contentType);
    requestBody_ = SharedBuffer::create(std::move(bytes));
  } else {
    requestBody_ = nullptr;
  }
  // 5-8. Flags: an upload listener forces a CORS preflight in the standard; the loader derives preflight need from the
  // request itself (deviation: a listener alone does not force one).
  uploadListenerFlag_ = upload_->hasAnyEventListeners();
  uploadCompleteFlag_ = !requestBody_ || requestBody_->size() == 0;
  timedOutFlag_ = false;
  sendFlag_ = true;
  resetResponse();
  loader::ResourceRequest request = buildRequest();
  const uint64_t generation = ++generation_;
  if (!async_) {
    sendSync(request, es);
    return;
  }
  // 11.? Asynchronous: loadstart at the request (and at its upload when there is a body), then fetch.
  keepAlive_ = RefPtr<XMLHttpRequest>(this);
  fireProgress(*this, "loadstart", 0, 0);
  if (generation != generation_ || !sendFlag_) return;  // a loadstart handler called abort() or open()
  if (!uploadCompleteFlag_ && uploadListenerFlag_) {
    fireProgress(*upload_, "loadstart", 0, static_cast<double>(requestBody_->size()));
    if (generation != generation_ || !sendFlag_) return;
  }
  if (!context_) return;  // a loadstart handler retired the frame; contextDestroyed() already ended the request
  // Chrome parity: only http(s), data: and blob: are fetchable (file: from a page is a network error).
  if (!(url_.isHttpFamily() || url_.isDataURL() || url_.isBlobURL())) {
    RefPtr<XMLHttpRequest> self(this);
    context_->eventLoop().postTask(TaskSource::Networking, [self, generation] {
      if (self->generation_ == generation && self->sendFlag_) self->requestErrorSteps(ErrorKind::Error);
    }, &context_->taskGroup());
    return;
  }
  resource_ = context_->fetcher().fetch(request, this);
}

// XHR §4.5.6 send() step 12 (synchronous flag set): fetch to completion, then "handle response end-of-body". Errors
// are thrown after the request error steps' state changes (no events).
void XMLHttpRequest::sendSync(const loader::ResourceRequest& request, ExceptionState& es) {
  auto fail = [&](DOMExceptionCode code, const std::string& message) {
    state_ = State::Done;
    sendFlag_ = false;
    resetResponse();
    es.throwDOMException(code, String::fromUtf8(message));
  };
  if (!(url_.isHttpFamily() || url_.isDataURL() || url_.isBlobURL()))
    return fail(DOMExceptionCode::NetworkError, "Failed to load '" + url_.serialize() + "': URL scheme is not supported.");
  RefPtr<loader::Resource> resource = context_->fetcher().fetchSync(request);
  if (resource->status() != loader::Resource::Status::Finished) {
    if (resource->error() == loader::LoadError::Timeout) {
      timedOutFlag_ = true;
      return fail(DOMExceptionCode::TimeoutError, "Failed to load '" + url_.serialize() + "': timed out.");
    }
    return fail(DOMExceptionCode::NetworkError, "Failed to load '" + url_.serialize() + "'.");
  }
  applyResponse(resource->response());
  ByteSpan data = resource->dataSpan();
  responseBody_.assign(data.begin(), data.end());
  receivedBytes_ = static_cast<double>(responseBody_.size());
  handleResponseEndOfBody();
}

// --- response handling --------------------------------------------------------------------------------------------

// XHR §4.5.6 "process response": the status line and the headers script may see (CORS-exposed ones for a cross-origin
// response; Set-Cookie / Set-Cookie2 are never exposed).
void XMLHttpRequest::applyResponse(const loader::ResourceResponse& r) {
  response_ = r;
  haveResponse_ = true;
  loader::ResourceRequest request;
  if (context_) request.origin = context_->origin();
  if (r.url.isHttpFamily() && isCrossOriginResponse(request, r))
    response_.headers = loader::corsFilteredHeaders(r.headers, withCredentials_);
  loader::HttpHeaders filtered;
  for (const auto& [name, value] : response_.headers.list)
    if (!Headers::isForbiddenResponseHeaderName(name)) filtered.list.emplace_back(name, value);
  response_.headers = filtered;
  status_ = static_cast<unsigned short>(r.status ? r.status : 200);
  statusText_ = r.status ? r.statusText : (r.statusText.empty() ? "OK" : r.statusText);
}

// The upload side of a finished request body (XHR "process request end-of-body"): progress, load, loadend.
void XMLHttpRequest::finishUploadSuccess() {
  if (uploadCompleteFlag_) return;
  uploadCompleteFlag_ = true;
  if (!uploadListenerFlag_) return;
  double length = requestBody_ ? static_cast<double>(requestBody_->size()) : 0;
  fireProgress(*upload_, "progress", length, length);
  fireProgress(*upload_, "load", length, length);
  fireProgress(*upload_, "loadend", length, length);
}

void XMLHttpRequest::responseReceived(loader::Resource&, const loader::ResourceResponse& response) {
  if (!sendFlag_ || !async_) return;
  const uint64_t generation = generation_;
  finishUploadSuccess();
  if (generation != generation_ || !sendFlag_) return;
  applyResponse(response);
  changeState(State::HeadersReceived);
}

void XMLHttpRequest::dataReceived(loader::Resource&, ByteSpan chunk) {
  if (!sendFlag_ || !async_ || !haveResponse_) return;
  const uint64_t generation = generation_;
  responseBody_.insert(responseBody_.end(), chunk.begin(), chunk.end());
  receivedBytes_ = static_cast<double>(responseBody_.size());
  if (state_ == State::HeadersReceived) {
    changeState(State::Loading);
    if (generation != generation_ || !sendFlag_) return;
  }
  double total = 0;
  if (!response_.headers.has("content-encoding"))
    if (auto length = response_.headers.get("content-length")) total = parseDouble(*length).value_or(0);
  lastProgressLoaded_ = receivedBytes_;
  fireProgress(*this, "progress", receivedBytes_, total);
}

// XHR §4.5.6 send() "handle response end-of-body": progress (asynchronous requests only), then DONE with
// readystatechange; a readystatechange handler that aborted or re-opened the request ends the sequence; then load
// and loadend.
void XMLHttpRequest::handleResponseEndOfBody() {
  const uint64_t generation = generation_;
  RefPtr<XMLHttpRequest> keep = this;
  double total = 0;
  if (!response_.headers.has("content-encoding"))
    if (auto length = response_.headers.get("content-length")) total = parseDouble(*length).value_or(0);
  double loaded = receivedBytes_;
  // Chrome coalesces the end-of-body progress with the progress event of the last chunk (its progress throttle
  // flushes a pending event only): none is repeated for bytes already reported.
  if (async_) {
    if (lastProgressLoaded_ != loaded) fireProgress(*this, "progress", loaded, total);
    if (generation != generation_ || !sendFlag_) return;
  }
  sendFlag_ = false;
  changeState(State::Done);
  if (generation != generation_ || state_ != State::Done) return;
  fireProgress(*this, "load", loaded, total);
  if (generation != generation_ || state_ != State::Done) return;
  fireProgress(*this, "loadend", loaded, total);
  if (generation == generation_) keepAlive_ = nullptr;
}

void XMLHttpRequest::loadFinished(loader::Resource& resource) {
  if (!sendFlag_ || !async_) return;
  if (!haveResponse_) {  // a resource that delivered no responseReceived (cannot happen with ResourceFetcher)
    responseReceived(resource, resource.response());
    if (!sendFlag_) return;
  }
  resource_ = nullptr;
  handleResponseEndOfBody();
}

void XMLHttpRequest::loadFailed(loader::Resource&, loader::LoadError error) {
  resource_ = nullptr;
  if (!sendFlag_ || !async_) return;
  if (error == loader::LoadError::Cancelled) return;  // abort(): its request error steps already ran
  if (error == loader::LoadError::Timeout) {
    timedOutFlag_ = true;
    requestErrorSteps(ErrorKind::Timeout);
  } else {
    requestErrorSteps(ErrorKind::Error);
  }
}

// XHR §4.5.6 "request error steps" for event `error`, `abort` or `timeout`: DONE, a network-error response, then the
// events at the upload (if it was not complete) and at the request.
void XMLHttpRequest::requestErrorSteps(ErrorKind kind) {
  const char* type = kind == ErrorKind::Abort ? "abort" : kind == ErrorKind::Timeout ? "timeout" : "error";
  RefPtr<XMLHttpRequest> keep(this);
  const uint64_t generation = generation_;
  sendFlag_ = false;
  resetResponse();
  changeState(State::Done);
  if (generation == generation_ && !uploadCompleteFlag_) {
    uploadCompleteFlag_ = true;
    if (uploadListenerFlag_) {
      fireProgress(*upload_, type, 0, 0);
      fireProgress(*upload_, "loadend", 0, 0);
    }
  }
  if (generation != generation_) return;
  fireProgress(*this, type, 0, 0);
  if (generation != generation_) return;
  fireProgress(*this, "loadend", 0, 0);
  if (generation == generation_) keepAlive_ = nullptr;
}

// XHR §4.5.7 abort(): terminate the fetch; an in-flight request runs the request error steps for `abort`; a DONE
// request returns to UNSENT without an event.
void XMLHttpRequest::abort() {
  RefPtr<XMLHttpRequest> keep(this);
  terminateFetch();
  const bool active = (state_ == State::Opened && sendFlag_) || state_ == State::HeadersReceived || state_ == State::Loading;
  if (active) {
    ++generation_;
    const uint64_t generation = generation_;
    requestErrorSteps(ErrorKind::Abort);
    if (generation != generation_) return;
  }
  if (state_ == State::Done) {
    state_ = State::Unsent;
    resetResponse();
  }
  keepAlive_ = nullptr;
}

// --- response accessors -------------------------------------------------------------------------------------------

String XMLHttpRequest::responseURL() const {
  if (!haveResponse_ || !response_.url.isValid()) return String::emptyString();
  return String::fromUtf8(response_.url.serialize(true));  // the fragment is dropped
}

// XHR §4.6.4 getResponseHeader(): null before HEADERS_RECEIVED; same-named values combined with ", ".
std::optional<std::string> XMLHttpRequest::getResponseHeader(const std::string& name) const {
  if (state_ == State::Unsent || state_ == State::Opened || !haveResponse_ || !Headers::isValidName(name)) return std::nullopt;
  return response_.headers.get(name);
}

// XHR §4.6.5 getAllResponseHeaders(): "name: value\r\n" per header of the sorted-and-combined list (lowercase names).
std::string XMLHttpRequest::getAllResponseHeaders() const {
  if (state_ == State::Unsent || state_ == State::Opened || !haveResponse_) return std::string();
  std::vector<std::string> names;
  for (const auto& kv : response_.headers.list) names.push_back(kv.first);
  std::sort(names.begin(), names.end());
  names.erase(std::unique(names.begin(), names.end()), names.end());
  std::string out;
  for (const std::string& name : names) out += name + ": " + response_.headers.get(name).value_or("") + "\r\n";
  return out;
}

// XHR §4.6.8 "final MIME type": the override, else the response's Content-Type, else text/xml.
std::string XMLHttpRequest::finalMimeType() const {
  if (!overrideMime_.empty()) return overrideMime_;
  if (auto type = response_.headers.get("content-type"))
    if (auto mime = loader::extractMimeType(*type)) return mime->essence();
  return "text/xml";
}

// XHR §4.6.8 response, Blob case: the serialized final MIME type, parameters included (the override's charset kept).
String XMLHttpRequest::finalMimeTypeSerialized() const {
  if (!overrideMime_.empty())
    return String::fromUtf8(overrideCharset_.empty() ? overrideMime_ : overrideMime_ + ";charset=" + overrideCharset_);
  String serialized = serializedMimeType(response_.headers.get("content-type").value_or(""));
  return serialized.isEmpty() ? String("text/xml") : serialized;
}

// XHR §4.6.8 "final charset": the override's, else the response Content-Type's; empty when neither names one.
std::string XMLHttpRequest::finalCharset() const {
  if (!overrideCharset_.empty()) return overrideCharset_;
  if (auto type = response_.headers.get("content-type"))
    if (auto mime = loader::extractMimeType(*type)) return mime->parameter("charset").value_or("");
  return std::string();
}

// XHR §4.6.8 "text response": decoded with the final charset (a BOM wins), UTF-8 when none.
String XMLHttpRequest::decodedText() const {
  std::string charset = finalCharset();
  auto id = charset.empty() ? std::nullopt : encoding::encodingForLabel(std::string_view(charset));
  return encoding::decode(responseBody_, id.value_or(encoding::EncodingId::Utf8));
}

// XHR §4.6.9 responseText.
String XMLHttpRequest::responseText(ExceptionState& es) {
  if (responseType_ != XMLHttpRequestResponseType::Empty && responseType_ != XMLHttpRequestResponseType::Text) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The value is only accessible if the object's 'responseType' is '' or 'text'.");
    return String::emptyString();
  }
  if (state_ != State::Loading && state_ != State::Done) return String::emptyString();
  if (!haveResponse_) return String::emptyString();
  return decodedText();
}

// XHR §4.6.8 "document response": HTML (only for responseType "document") or XML parse of the body; null on failure.
RefPtr<dom::Document> XMLHttpRequest::parseDocument(bool htmlAllowed) {
  std::string mime = finalMimeType();
  const bool html = mime == "text/html", xml = loader::isXMLMimeType(mime);
  if ((html && !htmlAllowed) || (!html && !xml) || !haveResponse_) return nullptr;
  dom::Document::Init init;
  init.url = response_.url.isValid() ? response_.url : url_;
  init.type = html ? dom::DocumentType_::HTML : dom::DocumentType_::XML;
  init.contentType = mime;
  init.inertScripting = true;
  RefPtr<dom::Document> document = dom::Document::create(init);
  std::string charset = finalCharset();
  auto id = charset.empty() ? std::nullopt : encoding::encodingForLabel(std::string_view(charset));
  if (html && !id) id = html::prescanForEncoding(ByteSpan(responseBody_.data(), std::min<size_t>(responseBody_.size(), 1024)));
  String text = encoding::decode(responseBody_, id.value_or(encoding::EncodingId::Utf8));
  document->setCharacterSet(String(encoding::encodingName(id.value_or(encoding::EncodingId::Utf8))));
  if (html) {
    html::parseDocument(*document, text.view());
    document->setReadyState(dom::DocumentReadyState::Complete);
  } else if (!html::parseXMLDocument(*document, text.view())) {
    return nullptr;  // not well-formed: no document response
  }
  return document;
}

// XHR §4.6.10 responseXML.
dom::Document* XMLHttpRequest::responseXML(ExceptionState& es) {
  if (responseType_ != XMLHttpRequestResponseType::Empty && responseType_ != XMLHttpRequestResponseType::Document) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The value is only accessible if the object's 'responseType' is '' or 'document'.");
    return nullptr;
  }
  if (state_ != State::Done) return nullptr;
  if (!responseDocumentParsed_) {
    responseDocumentParsed_ = true;
    responseDocument_ = parseDocument(responseType_ == XMLHttpRequestResponseType::Document);
  }
  return responseDocument_.get();
}

// XHR §4.6.8 response.
XMLHttpRequest::ResponseValue XMLHttpRequest::response(ExceptionState& es) {
  ResponseValue out;
  switch (responseType_) {
    case XMLHttpRequestResponseType::Empty:
    case XMLHttpRequestResponseType::Text:
      out.kind = ResponseValue::Kind::Text;
      out.text = responseText(es);
      return out;
    default:
      break;
  }
  if (state_ != State::Done || !haveResponse_) return out;  // null
  switch (responseType_) {
    case XMLHttpRequestResponseType::ArrayBuffer:
      out.kind = ResponseValue::Kind::ArrayBuffer;
      out.bytes = responseBody_;
      break;
    case XMLHttpRequestResponseType::Blob:
      out.kind = ResponseValue::Kind::Blob;
      out.blob = Blob::create(SharedBuffer::create(Bytes(responseBody_)),
                              Blob::normalizeType(finalMimeTypeSerialized()));
      break;
    case XMLHttpRequestResponseType::Document: {
      dom::Document* document = responseXML(es);
      if (document) {
        out.kind = ResponseValue::Kind::Document;
        out.document = RefPtr<dom::Document>(document);
      }
      break;
    }
    case XMLHttpRequestResponseType::Json:
      if (!responseBody_.empty()) {  // an empty body is null; the binding parses the text (null on a syntax error)
        out.kind = ResponseValue::Kind::Json;
        out.text = encoding::utf8Decode(responseBody_);
      }
      break;
    default:
      break;
  }
  return out;
}

}  // namespace web::webapi
