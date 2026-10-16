// WebSockets Standard. Wave-0 subset (w0-webapi-browser); owner: webapi-websocket-eventsource.
#include "webapi/websocket/websocket.h"

#include "base/event_loop.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/events/ui_events.h"
#include "dom/execution_context.h"

namespace web::webapi {

// WebSockets §3.1 constructor steps: parse, map http(s) to ws(s), reject fragments and other schemes, check the
// protocol list for duplicates.
RefPtr<WebSocket> WebSocket::create(dom::ExecutionContext& context, const String& input,
                                    const std::vector<String>& protocols, ExceptionState& es) {
  url::URL parsed = url::URL::parse(input.toWellFormed().view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("Failed to construct 'WebSocket': The URL '") + input +
                                                            "' is invalid.");
    return nullptr;
  }
  if (parsed.scheme() == "http") parsed.setProtocol(u"ws");
  if (parsed.scheme() == "https") parsed.setProtocol(u"wss");
  if ((parsed.scheme() != "ws" && parsed.scheme() != "wss") || parsed.fragment()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String("Failed to construct 'WebSocket': The URL's scheme must be either 'http', 'https', 'ws', or 'wss'."));
    return nullptr;
  }
  for (size_t i = 0; i < protocols.size(); ++i)
    for (size_t j = i + 1; j < protocols.size(); ++j)
      if (protocols[i] == protocols[j]) {
        es.throwDOMException(DOMExceptionCode::SyntaxError, String("Failed to construct 'WebSocket': The subprotocol '") +
                                                                protocols[i] + "' is duplicated.");
        return nullptr;
      }
  RefPtr<WebSocket> socket = adoptRef(new WebSocket(context, parsed));
  RefPtr<WebSocket> keep = socket;
  context.eventLoop().postTask(TaskSource::WebSocket, [keep] { keep->failConnection(); }, &context.taskGroup());
  return socket;
}

WebSocket::~WebSocket() = default;

// WebSockets §4 "fail the WebSocket connection": error, then close with 1006.
void WebSocket::failConnection() {
  if (state_ == State::Closed) return;
  state_ = State::Closed;
  dispatchSimpleEvent(AtomicString("error"));
  dom::CloseEvent::Init init;
  init.wasClean = false;
  init.code = 1006;
  dispatchEvent(*makeRef<dom::CloseEvent>(AtomicString("close"), init));
}

void WebSocket::close(std::optional<unsigned short> code, const std::optional<String>& reason, ExceptionState& es) {
  if (code && *code != 1000 && (*code < 3000 || *code > 4999)) {
    es.throwDOMException(DOMExceptionCode::InvalidAccessError,
                         String("Failed to execute 'close' on 'WebSocket': The close code must be either 1000, or between 3000 and 4999."));
    return;
  }
  if (reason && reason->toUtf8().size() > 123) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String("Failed to execute 'close' on 'WebSocket': The close reason must not be greater than 123 UTF-8 bytes."));
    return;
  }
  if (state_ == State::Connecting || state_ == State::Open) state_ = State::Closing;
}

void WebSocket::send(const String& data, ExceptionState& es) {
  if (state_ == State::Connecting) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Failed to execute 'send' on 'WebSocket': Still in CONNECTING state.");
    return;
  }
  if (state_ != State::Open) bufferedAmount_ += data.toUtf8().size();
}

void WebSocket::send(ByteSpan data, ExceptionState& es) {
  if (state_ == State::Connecting) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Failed to execute 'send' on 'WebSocket': Still in CONNECTING state.");
    return;
  }
  if (state_ != State::Open) bufferedAmount_ += data.size();
}

}  // namespace web::webapi
