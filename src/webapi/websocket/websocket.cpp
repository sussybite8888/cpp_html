// WebSockets Standard (https://websockets.spec.whatwg.org/): the WebSocket interface over ws::Connection. The connection
// thread reports through a sink; every event is forwarded to the context's event loop (EventLoop::postCrossThread) and
// delivered there in order, so script sees the standard's task sequence: open, message*, error?, close.
// Owner: webapi-websocket-eventsource.
#include "webapi/websocket/websocket.h"

#include <algorithm>
#include <thread>

#include "base/event_loop.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/events/ui_events.h"
#include "loader/cookie_jar.h"
#include "loader/resource_loader.h"
#include "webapi/file/blob.h"
#include "webapi/websocket/ws_script_data.h"

namespace web::webapi {

namespace {

String text(const std::string& utf8) { return String::fromUtf8(utf8); }
constexpr unsigned kMaxReasonBytes = 123;  // §3.1 close(): a Close frame holds at most 125 bytes, two are the code

}  // namespace

// §3.1 constructor.
RefPtr<WebSocket> WebSocket::create(dom::ExecutionContext& context, const String& input, const WebSocketProtocols& protocolArg,
                                    ExceptionState& es) {
  url::URL parsed = url::URL::parse(input.view(), &context.baseURL());  // steps 1-2
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, text("The URL '" + input.toUtf8() + "' is invalid."));
    return nullptr;
  }
  if (parsed.scheme() == "http") parsed.setProtocol(String("ws"));  // step 4
  else if (parsed.scheme() == "https") parsed.setProtocol(String("wss"));
  if (parsed.scheme() != "ws" && parsed.scheme() != "wss") {  // step 5
    es.throwDOMException(DOMExceptionCode::SyntaxError, text("The URL's scheme must be either 'http', 'https', 'ws', or 'wss'. '" +
                                                           parsed.scheme() + "' is not allowed."));
    return nullptr;
  }
  if (parsed.fragment()) {  // step 6
    es.throwDOMException(DOMExceptionCode::SyntaxError, text("The URL contains a fragment identifier ('#" + *parsed.fragment() +
                                                           "'). Fragment identifiers are not allowed in WebSocket URLs."));
    return nullptr;
  }
  // Steps 7-8: a protocol is a token and none repeats.
  std::vector<std::string> protocols;
  if (const auto* one = std::get_if<String>(&protocolArg)) {
    if (!one->isNull()) protocols.push_back(one->toUtf8());
  } else {
    for (const String& p : std::get<std::vector<String>>(protocolArg)) protocols.push_back(p.toUtf8());
  }
  for (size_t i = 0; i < protocols.size(); ++i) {
    if (!ws::isToken(protocols[i])) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, text("The subprotocol '" + protocols[i] + "' is invalid."));
      return nullptr;
    }
    if (std::find(protocols.begin(), protocols.begin() + static_cast<std::ptrdiff_t>(i), protocols[i]) != protocols.begin() + static_cast<std::ptrdiff_t>(i)) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, text("The subprotocol '" + protocols[i] + "' is duplicated."));
      return nullptr;
    }
  }
  // Mixed Content §5.1 (as Chrome enforces it): an insecure ws: connection from a secure page is blocked unless the target is
  // potentially trustworthy (loopback).
  if (parsed.scheme() == "ws" && context.url().scheme() == "https" && !loader::isPotentiallyTrustworthy(parsed)) {
    es.throwDOMException(DOMExceptionCode::SecurityError, "An insecure WebSocket connection may not be initiated from a page loaded over HTTPS.");
    return nullptr;
  }
  RefPtr<WebSocket> socket = adoptRef(new WebSocket(context, std::move(parsed)));
  socket->start(std::move(protocols));
  return socket;
}

WebSocket::WebSocket(dom::ExecutionContext& context, url::URL u) : context_(&context), url_(std::move(u)) {
  context.addContextDestroyedObserver(this);
}

WebSocket::~WebSocket() { detach(); }

// Stops the connection without events: the thread sends Close 1001 (§7.1.7 "going away") when it is open.
void WebSocket::detach() {
  if (context_) context_->removeContextDestroyedObserver(this);
  context_ = nullptr;
  if (connection_) connection_->abort();
  connection_.reset();
  if (link_) {
    std::lock_guard<std::mutex> lock(link_->mutex);
    link_->loop = nullptr;
    link_->owner = nullptr;
  }
}

// Virtual time (headless runs) only advances while nothing is in flight, and the loop cannot see a connection thread:
// it would jump to the page's next timer before the handshake or an echo reply arrives. While one is expected
// (CONNECTING, CLOSING, both bounded by their timeouts, or a short window after a send or a message while OPEN) a ready
// task keeps the loop from idling, pausing 1 ms of real time per turn. The OPEN case also has a budget for the life of
// the socket that traffic cannot renew: a server that keeps pushing, or a page that answers every message, would
// otherwise stop the page's timers for good. The principled fix is a pause counter on EventLoop (a contract change
// request).
bool WebSocket::openBudgetSpent() const {
  return std::chrono::duration<double>(openPumped_).count() >= ws::testHooks().openPumpSeconds.load();
}

void WebSocket::pumpVirtualTime() {
  if (pumping_ || !context_ || !context_->eventLoop().virtualTimeEnabled()) return;
  auto posted = std::chrono::steady_clock::now();
  bool open = state_ == State::Open;
  bool busy = state_ == State::Connecting || state_ == State::Closing || (open && posted < awaitingUntil_ && !openBudgetSpent());
  if (!busy) return;
  pumping_ = true;
  RefPtr<WebSocket> keep(this);
  context_->eventLoop().postTask(TaskSource::WebSocket,
                                 [keep, posted, open] {
                                   keep->pumping_ = false;
                                   std::this_thread::sleep_for(std::chrono::milliseconds(1));
                                   if (open) keep->openPumped_ += std::chrono::steady_clock::now() - posted;
                                   keep->pumpVirtualTime();
                                 },
                                 &context_->taskGroup());
}

void WebSocket::expectReply(int milliseconds) {
  awaitingUntil_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
  pumpVirtualTime();
}

// Past the budget, a server that never pauses still keeps a task queued, and virtual time only moves when the loop
// idles: let it pass with the real time the traffic takes, so that timers fire under a flood too.
void WebSocket::passTimeUnderTraffic() {
  if (!context_ || !context_->eventLoop().virtualTimeEnabled() || !openBudgetSpent()) return;
  auto now = std::chrono::steady_clock::now();
  double elapsed = std::chrono::duration<double>(now - lastDelivery_).count();
  lastDelivery_ = now;
  if (context_->fetcher().inFlightCount() == 0) context_->eventLoop().advanceVirtualTime(std::min(elapsed, 0.01));
}

void WebSocket::contextDestroyed(dom::ExecutionContext&) {
  context_ = nullptr;  // the context is about to be freed; nothing may touch it again
  detach();
  state_ = State::Closed;
}

void WebSocket::traceJS(JSTracer& tracer) const {
  dom::EventTarget::traceJS(tracer);
  handlers_.trace(tracer);
}

bool WebSocket::hasPendingActivity() const {
  if (finishing_) return true;
  switch (state_) {
    case State::Connecting:
      if (hasEventListeners(AtomicString("open"))) return true;
      [[fallthrough]];
    case State::Open:
      if (hasEventListeners(AtomicString("message"))) return true;
      [[fallthrough]];
    case State::Closing:
      return hasEventListeners(AtomicString("error")) || hasEventListeners(AtomicString("close")) || bufferedAmount_ > 0;
    case State::Closed:
      return false;
  }
  return false;
}

// §3.1 step 9 "establish a WebSocket connection": a task fails the connection when it cannot even start.
void WebSocket::failLater() {
  RefPtr<WebSocket> keep(this);
  context_->eventLoop().postTask(TaskSource::WebSocket,
                                 [keep] {
                                   if (keep->state_ == State::Closed) return;
                                   keep->finish(false, 1006, "", true);
                                 },
                                 &context_->taskGroup());
}

void WebSocket::start(std::vector<std::string> protocols) {
  loader::ResourceRequest probe;  // connect-src and similar policy hooks see the request
  probe.url = url_;
  probe.type = loader::ResourceType::Fetch;
  probe.origin = context_->origin();
  if (!context_->fetcher().policy().allowRequest(probe)) return failLater();

  ws::Connection::Options options;
  options.target.host = url_.host() ? url_.host()->serialize() : std::string();
  if (!options.target.host.empty() && options.target.host.front() == '[') options.target.host = options.target.host.substr(1, options.target.host.size() - 2);
  options.target.tls = url_.scheme() == "wss";
  options.target.port = url_.port().value_or(options.target.tls ? 443 : 80);
  ws::HandshakeRequest& r = options.request;
  r.target = url_.serializePath() + (url_.query() ? "?" + *url_.query() : std::string());
  r.host = url_.serializeHost();
  r.origin = context_->origin();
  r.protocols = std::move(protocols);
  r.userAgent = context_->fetcher().policy().userAgent();
  // Cookies travel as for the equivalent HTTP request (ws -> http, wss -> https).
  url::URL cookieUrl = url_;
  cookieUrl.setProtocol(String(options.target.tls ? "https" : "http"));
  loader::CookieJar& jar = context_->fetcher().cookieJar();
  r.cookie = jar.cookieHeader(cookieUrl,
                              loader::isSameSite(context_->url(), cookieUrl) ? loader::SiteContext::SameSite : loader::SiteContext::CrossSite, true);

  link_ = std::make_shared<Link>();
  link_->loop = &context_->eventLoop();
  link_->owner = this;
  std::shared_ptr<Link> link = link_;
  options.sink = [link](ws::ConnectionEvent&& event) {  // connection thread
    auto shared = std::make_shared<ws::ConnectionEvent>(std::move(event));
    std::lock_guard<std::mutex> lock(link->mutex);
    if (!link->loop) return;
    link->loop->postCrossThread([link, shared] {
      if (link->owner) link->owner->handle(std::move(*shared));
    });
  };
  connection_ = ws::Connection::start(std::move(options));
  pumpVirtualTime();
}

// A connection event, on the main thread (§4 "when the WebSocket connection is established / a message is received /
// the WebSocket connection is closed").
void WebSocket::handle(ws::ConnectionEvent&& event) {
  RefPtr<WebSocket> keep(this);
  using Kind = ws::ConnectionEvent::Kind;
  switch (event.kind) {
    case Kind::Open: {
      if (state_ != State::Connecting || !context_) return;
      protocol_ = String::fromUtf8(event.text);
      url::URL cookieUrl = url_;
      cookieUrl.setProtocol(String(url_.scheme() == "wss" ? "https" : "http"));
      for (const std::string& cookie : event.setCookies) context_->fetcher().cookieJar().setCookieFromHeader(cookieUrl, cookie, true);
      state_ = State::Open;
      dispatchSimpleEvent(AtomicString("open"));
      expectReply(250);  // a server often speaks first
      break;
    }
    case Kind::Text:
    case Kind::Binary:
      deliverMessage(std::move(event));
      break;
    case Kind::Sent:
      bufferedAmount_ -= std::min<uint64_t>(bufferedAmount_, event.sentBytes);
      break;
    case Kind::Closing:  // the server started the closing handshake (§4 "start the WebSocket closing handshake")
      if (state_ == State::Open) state_ = State::Closing;
      pumpVirtualTime();
      break;
    case Kind::Closed:
      finish(event.clean, event.code, event.text, event.error);
      break;
  }
}

// §4 "when a WebSocket message has been received": only while OPEN; text is a string, binary a Blob or an ArrayBuffer.
void WebSocket::deliverMessage(ws::ConnectionEvent&& event) {
  size_t size = event.data.size();
  std::shared_ptr<ws::Connection> connection = connection_;
  if (state_ == State::Open && context_) {
    if (tap_) tap_(event.kind == ws::ConnectionEvent::Kind::Text, event.data);
    dom::MessageEvent::Init init;
    init.origin = String::fromUtf8(url_.origin());
    if (event.kind == ws::ConnectionEvent::Kind::Text) {
      init.data = makeMessageData(*context_, MessageDataKind::String, String::fromUtf8(std::string_view(reinterpret_cast<const char*>(event.data.data()), size)), nullptr);
    } else {
      init.data = makeMessageData(*context_, binaryType_ == BinaryType::Blob ? MessageDataKind::Blob : MessageDataKind::ArrayBuffer,
                                  String::emptyString(), SharedBuffer::create(std::move(event.data)));
    }
    dispatchEvent(*makeRef<dom::MessageEvent>(AtomicString("message"), init));
    expectReply(50);  // more of a burst may follow
    passTimeUnderTraffic();
  }
  if (connection) connection->consumed(size);
}

// §4 "the WebSocket connection is closed": CLOSED, an error event when the connection was failed, then close.
void WebSocket::finish(bool clean, uint16_t code, const std::string& reason, bool error) {
  RefPtr<WebSocket> keep(this);
  if (state_ == State::Closed) return;
  state_ = State::Closed;
  if (connection_) connection_->abort();  // a no-op for a finished thread; silences a failure raised from a task
  connection_.reset();
  if (link_) link_->owner = nullptr;
  finishing_ = true;  // a collection triggered by the error handler must not drop the close handler (cf. XMLHttpRequest)
  if (error) dispatchSimpleEvent(AtomicString("error"));
  dom::CloseEvent::Init init;
  init.wasClean = clean;
  init.code = code;
  init.reason = String::fromUtf8(reason);
  dispatchEvent(*makeRef<dom::CloseEvent>(AtomicString("close"), init));
  finishing_ = false;
}

// §3.1 close(code, reason).
void WebSocket::close(std::optional<unsigned short> code, const std::optional<String>& reason, ExceptionState& es) {
  if (code && *code != 1000 && (*code < 3000 || *code > 4999)) {  // step 1
    es.throwDOMException(DOMExceptionCode::InvalidAccessError, text("The code must be either 1000, or between 3000 and 4999. " +
                                                                  std::to_string(*code) + " is neither."));
    return;
  }
  std::string reasonBytes = code && reason ? reason->toUtf8() : std::string();  // step 2: a reason without a code is ignored
  if (reasonBytes.size() > kMaxReasonBytes) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The message must not be greater than 123 bytes.");
    return;
  }
  if (state_ == State::Closing || state_ == State::Closed) return;  // step 3
  if (state_ == State::Connecting) {  // step 4: fail the connection; the page sees error and close (1006)
    state_ = State::Closing;
    if (connection_) connection_->abort();
    connection_.reset();
    if (link_) link_->owner = nullptr;
    if (context_) failLater();
    return;
  }
  state_ = State::Closing;  // step 5: start the closing handshake
  connection_->close(code.value_or(0), reasonBytes);
  pumpVirtualTime();
}

// §3.1 send(data).
void WebSocket::send(const WebSocketSendData& data, ExceptionState& es) {
  if (state_ == State::Connecting) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Still in CONNECTING state.");
    return;
  }
  ws::Opcode opcode = ws::Opcode::Binary;
  Bytes payload;
  if (const auto* text = std::get_if<String>(&data)) {
    opcode = ws::Opcode::Text;
    std::string utf8 = text->toUtf8();
    payload.assign(utf8.begin(), utf8.end());
  } else if (const auto* bytes = std::get_if<Bytes>(&data)) {
    payload = *bytes;
  } else if (const RefPtr<Blob>& blob = std::get<RefPtr<Blob>>(data); blob && blob->data()) {
    payload.assign(blob->data()->span().begin(), blob->data()->span().end());
  }
  bufferedAmount_ += payload.size();  // also while CLOSING or CLOSED, where it is never sent (and never drains)
  if (state_ == State::Open && connection_) {
    connection_->send(opcode, std::move(payload));
    expectReply(250);
  }
}

}  // namespace web::webapi
