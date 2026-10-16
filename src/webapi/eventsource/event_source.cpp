// HTML §9.2 server-sent events. Wave-0 stubs (w0-webapi-browser): the parser yields no events; the connection
// fails as a task (readyState CLOSED, then an error event). Owner: webapi-websocket-eventsource.
#include "webapi/eventsource/event_source.h"

#include "base/event_loop.h"
#include "dom/execution_context.h"

namespace web::webapi {

std::vector<EventStreamParser::Event> EventStreamParser::feed(std::string_view) { return {}; }
void EventStreamParser::processLine(const std::string&, std::vector<Event>&) {}

RefPtr<EventSource> EventSource::create(dom::ExecutionContext& context, const String& input,
                                        const EventSourceInit& init, ExceptionState& es) {
  url::URL parsed = url::URL::parse(input.view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "Failed to construct 'EventSource': The URL is invalid.");
    return nullptr;
  }
  RefPtr<EventSource> source = adoptRef(new EventSource(context, parsed, init.withCredentials));
  RefPtr<EventSource> keep = source;
  context.eventLoop().postTask(TaskSource::Networking,
                               [keep] {
                                 if (keep->state_ == State::Closed) return;
                                 keep->state_ = State::Closed;
                                 keep->dispatchSimpleEvent(AtomicString("error"));
                               },
                               &context.taskGroup());
  return source;
}

EventSource::~EventSource() = default;

}  // namespace web::webapi
