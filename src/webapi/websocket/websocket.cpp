// WebSockets Standard. Wave-0 stubs (w0-webapi-browser): the connection fails as a task (error, then close with
// code 1006). Owner: webapi-websocket-eventsource.
#include "webapi/websocket/websocket.h"

#include "base/event_loop.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/events/ui_events.h"
#include "dom/execution_context.h"

namespace web::webapi {

RefPtr<WebSocket> WebSocket::create(dom::ExecutionContext& context, const String& input, const std::vector<String>&,
                                    ExceptionState& es) {
  url::URL parsed = url::URL::parse(input.view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "Failed to construct 'WebSocket': The URL is invalid.");
    return nullptr;
  }
  RefPtr<WebSocket> socket = adoptRef(new WebSocket(context, parsed));
  RefPtr<WebSocket> keep = socket;
  context.eventLoop().postTask(TaskSource::WebSocket, [keep] { keep->failConnection(); }, &context.taskGroup());
  return socket;
}

WebSocket::~WebSocket() = default;

// WebSockets §4 "fail the WebSocket connection".
void WebSocket::failConnection() {
  if (state_ == State::Closed) return;
  state_ = State::Closed;
  dispatchSimpleEvent(AtomicString("error"));
  dom::CloseEvent::Init init;
  init.code = 1006;
  dispatchEvent(*makeRef<dom::CloseEvent>(AtomicString("close"), init));
}

void WebSocket::close(std::optional<unsigned short>, const std::optional<String>&, ExceptionState&) {
  if (state_ == State::Connecting || state_ == State::Open) state_ = State::Closing;
}
void WebSocket::send(const String&, ExceptionState& es) {
  if (state_ == State::Connecting) es.throwDOMException(DOMExceptionCode::InvalidStateError, "Still in CONNECTING state.");
}
void WebSocket::send(ByteSpan, ExceptionState& es) {
  if (state_ == State::Connecting) es.throwDOMException(DOMExceptionCode::InvalidStateError, "Still in CONNECTING state.");
}

}  // namespace web::webapi
