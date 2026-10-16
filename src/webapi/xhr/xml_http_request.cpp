// XMLHttpRequest Standard. Wave-0 subset (w0-webapi-browser); owner: webapi-fetch-xhr.
#include "webapi/xhr/xml_http_request.h"

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/execution_context.h"
#include "encoding/encoding.h"

namespace web::webapi {

XMLHttpRequest::XMLHttpRequest(dom::ExecutionContext& context)
    : context_(&context), upload_(XMLHttpRequestUpload::create()) {}

XMLHttpRequest::~XMLHttpRequest() {
  if (resource_) resource_->removeClient(this);
}

RefPtr<XMLHttpRequest> XMLHttpRequest::create(dom::ExecutionContext& context, ExceptionState&) {
  return adoptRef(new XMLHttpRequest(context));
}

void XMLHttpRequest::open(const std::string& method, const String& u, ExceptionState& es) {
  open(method, u, true, std::nullopt, std::nullopt, es);
}

// XHR §3.5.1 open(): method validation, URL parsing against the settings object's base URL.
void XMLHttpRequest::open(const std::string& method, const String& u, bool async, const std::optional<String>&,
                          const std::optional<String>&, ExceptionState& es) {
  std::string upper = method;
  for (char& c : upper)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  if (upper == "CONNECT" || upper == "TRACE" || upper == "TRACK") {
    es.throwSecurityError(String("'") + String::fromUtf8(method) + "' HTTP method is unsupported.");
    return;
  }
  url::URL parsed = url::URL::parse(u.toWellFormed().view(), &context_->baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "Invalid URL");
    return;
  }
  if (resource_) resource_->removeClient(this);
  resource_ = nullptr;
  method_ = upper;
  url_ = parsed;
  async_ = async;
  sendFlag_ = false;
  requestHeaders_ = loader::HttpHeaders();
  status_ = 0;
  statusText_.clear();
  responseBody_.clear();
  if (state_ != State::Opened) {
    state_ = State::Opened;
    dispatchSimpleEvent(AtomicString("readystatechange"));
  }
}

void XMLHttpRequest::setRequestHeader(const std::string& name, const std::string& value, ExceptionState& es) {
  if (state_ != State::Opened || sendFlag_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object's state must be OPENED.");
    return;
  }
  requestHeaders_.append(name, value);
}

void XMLHttpRequest::setTimeout(unsigned long ms, ExceptionState&) { timeoutMs_ = ms; }

void XMLHttpRequest::setWithCredentials(bool v, ExceptionState& es) {
  if ((state_ != State::Unsent && state_ != State::Opened) || sendFlag_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The value may only be set if the object's state is UNSENT or OPENED.");
    return;
  }
  withCredentials_ = v;
}

void XMLHttpRequest::send(const XMLHttpRequestBody&, ExceptionState& es) {
  if (state_ != State::Opened || sendFlag_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object's state must be OPENED.");
    return;
  }
  sendFlag_ = true;
  // Wave 0: no XHR transport; complete with a network error as a task (XHR §3.5.6 "request error steps").
  RefPtr<XMLHttpRequest> self(this);
  context_->eventLoop().postTask(TaskSource::Networking, [self] { self->failWithNetworkError(); },
                                 &context_->taskGroup());
}

void XMLHttpRequest::failWithNetworkError() {
  if (!sendFlag_) return;
  sendFlag_ = false;
  state_ = State::Done;
  status_ = 0;
  dispatchSimpleEvent(AtomicString("readystatechange"));
  dispatchSimpleEvent(AtomicString("error"));
  dispatchSimpleEvent(AtomicString("loadend"));
}

void XMLHttpRequest::abort() {
  if (resource_) {
    resource_->removeClient(this);
    resource_->cancel();
    resource_ = nullptr;
  }
  bool wasSending = sendFlag_;
  sendFlag_ = false;
  if (wasSending && (state_ == State::Opened || state_ == State::HeadersReceived || state_ == State::Loading)) {
    state_ = State::Done;
    dispatchSimpleEvent(AtomicString("readystatechange"));
    dispatchSimpleEvent(AtomicString("abort"));
    dispatchSimpleEvent(AtomicString("loadend"));
  }
  if (state_ == State::Done) state_ = State::Unsent;
}

String XMLHttpRequest::responseURL() const {
  return response_.url.isValid() ? String::fromUtf8(response_.url.serialize(true)) : String::emptyString();
}

std::optional<std::string> XMLHttpRequest::getResponseHeader(const std::string& name) const {
  return response_.headers.get(name);
}

std::string XMLHttpRequest::getAllResponseHeaders() const {
  std::string out;
  for (const auto& [n, v] : response_.headers.list) out += n + ": " + v + "\r\n";
  return out;
}

void XMLHttpRequest::overrideMimeType(const String&, ExceptionState& es) {
  if (state_ == State::Loading || state_ == State::Done)
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "MimeType cannot be overridden when the state is LOADING or DONE.");
}

void XMLHttpRequest::setResponseType(XMLHttpRequestResponseType type, ExceptionState& es) {
  if (state_ == State::Loading || state_ == State::Done) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The response type cannot be set if the object's state is LOADING or DONE.");
    return;
  }
  responseType_ = type;
}

String XMLHttpRequest::responseText(ExceptionState& es) const {
  if (responseType_ != XMLHttpRequestResponseType::Empty && responseType_ != XMLHttpRequestResponseType::Text) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         "The value is only accessible if the object's 'responseType' is '' or 'text'.");
    return String();
  }
  return encoding::utf8Decode(responseBody_);
}

dom::Document* XMLHttpRequest::responseXML(ExceptionState&) const { return nullptr; }

bool XMLHttpRequest::hasPendingActivity() const { return sendFlag_ && hasAnyEventListeners(); }

void XMLHttpRequest::loadFinished(loader::Resource&) {}
void XMLHttpRequest::loadFailed(loader::Resource&, loader::LoadError) { failWithNetworkError(); }

}  // namespace web::webapi
