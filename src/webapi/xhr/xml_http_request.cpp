// XMLHttpRequest Standard. Wave-0 stubs (w0-webapi-browser): open() records the request; send() completes as a
// network error (readyState DONE, status 0, error + loadend events) in a task. Owner: webapi-fetch-xhr.
#include "webapi/xhr/xml_http_request.h"

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/execution_context.h"

namespace web::webapi {

XMLHttpRequest::XMLHttpRequest(dom::ExecutionContext& context) : context_(&context), upload_(XMLHttpRequestUpload::create()) {}
XMLHttpRequest::~XMLHttpRequest() {
  if (resource_) resource_->removeClient(this);
}
RefPtr<XMLHttpRequest> XMLHttpRequest::create(dom::ExecutionContext& context, ExceptionState&) {
  return adoptRef(new XMLHttpRequest(context));
}

void XMLHttpRequest::open(const std::string& method, const String& u, ExceptionState& es) {
  open(method, u, true, std::nullopt, std::nullopt, es);
}
void XMLHttpRequest::open(const std::string& method, const String& u, bool async, const std::optional<String>&,
                          const std::optional<String>&, ExceptionState& es) {
  url_ = url::URL::parse(u.view(), &context_->baseURL());
  if (!url_.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "Invalid URL");
    return;
  }
  method_ = method;
  async_ = async;
  sendFlag_ = false;
  state_ = State::Opened;
}
void XMLHttpRequest::setRequestHeader(const std::string& name, const std::string& value, ExceptionState&) {
  requestHeaders_.append(name, value);
}
void XMLHttpRequest::setTimeout(unsigned long ms, ExceptionState&) { timeoutMs_ = ms; }
void XMLHttpRequest::setWithCredentials(bool v, ExceptionState&) { withCredentials_ = v; }

void XMLHttpRequest::send(const XMLHttpRequestBody&, ExceptionState& es) {
  if (state_ != State::Opened || sendFlag_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The object's state must be OPENED.");
    return;
  }
  sendFlag_ = true;
  RefPtr<XMLHttpRequest> self(this);
  context_->eventLoop().postTask(TaskSource::Networking, [self] { self->failWithNetworkError(); }, &context_->taskGroup());
}

// XHR §3.5.6 "request error steps" (network error).
void XMLHttpRequest::failWithNetworkError() {
  if (!sendFlag_) return;
  sendFlag_ = false;
  state_ = State::Done;
  dispatchSimpleEvent(AtomicString("readystatechange"));
  dispatchSimpleEvent(AtomicString("error"));
  dispatchSimpleEvent(AtomicString("loadend"));
}

void XMLHttpRequest::abort() {
  sendFlag_ = false;
  state_ = State::Unsent;
}
String XMLHttpRequest::responseURL() const { return String::emptyString(); }
std::optional<std::string> XMLHttpRequest::getResponseHeader(const std::string& name) const { return response_.headers.get(name); }
std::string XMLHttpRequest::getAllResponseHeaders() const { return std::string(); }
void XMLHttpRequest::overrideMimeType(const String&, ExceptionState&) {}
void XMLHttpRequest::setResponseType(XMLHttpRequestResponseType type, ExceptionState&) { responseType_ = type; }
String XMLHttpRequest::responseText(ExceptionState&) const { return String::emptyString(); }
dom::Document* XMLHttpRequest::responseXML(ExceptionState&) const { return nullptr; }
bool XMLHttpRequest::hasPendingActivity() const { return sendFlag_ && hasAnyEventListeners(); }
void XMLHttpRequest::loadFinished(loader::Resource&) {}
void XMLHttpRequest::loadFailed(loader::Resource&, loader::LoadError) { failWithNetworkError(); }

}  // namespace web::webapi
