// HTML §9.2 server-sent events. Wave-0 subset (w0-webapi-browser); owner: webapi-websocket-eventsource.
#include "webapi/eventsource/event_source.h"

#include "base/event_loop.h"
#include "dom/execution_context.h"

namespace web::webapi {

// HTML §9.2.6: lines end at CRLF, LF or CR; a blank line dispatches the event.
std::vector<EventStreamParser::Event> EventStreamParser::feed(std::string_view chunk) {
  std::vector<Event> out;
  buffer_.append(chunk);
  if (!bomChecked_ && buffer_.size() >= 3) {
    if (buffer_.compare(0, 3, "\xEF\xBB\xBF") == 0) buffer_.erase(0, 3);
    bomChecked_ = true;
  }
  size_t start = 0;
  for (size_t i = 0; i < buffer_.size(); ++i) {
    char c = buffer_[i];
    if (c != '\n' && c != '\r') continue;
    if (c == '\r' && i + 1 == buffer_.size()) break;  // a CR at the end may be the first half of CRLF
    processLine(buffer_.substr(start, i - start), out);
    if (c == '\r' && buffer_[i + 1] == '\n') ++i;
    start = i + 1;
  }
  buffer_.erase(0, start);
  return out;
}

void EventStreamParser::processLine(const std::string& line, std::vector<Event>& out) {
  if (line.empty()) {
    // "dispatch the event": the data buffer loses its trailing LF; an empty buffer dispatches nothing.
    if (dataSeen_ && !data_.empty()) {
      if (data_.back() == '\n') data_.pop_back();
      out.push_back({eventType_.empty() ? String("message") : String::fromUtf8(eventType_), String::fromUtf8(data_),
                     lastEventId_});
    }
    data_.clear();
    eventType_.clear();
    dataSeen_ = false;
    return;
  }
  if (line[0] == ':') return;  // comment
  size_t colon = line.find(':');
  std::string field = colon == std::string::npos ? line : line.substr(0, colon);
  std::string value = colon == std::string::npos ? std::string() : line.substr(colon + 1);
  if (!value.empty() && value[0] == ' ') value.erase(0, 1);
  if (field == "event") {
    eventType_ = value;
  } else if (field == "data") {
    data_ += value + "\n";
    dataSeen_ = true;
  } else if (field == "id") {
    if (value.find('\0') == std::string::npos) lastEventId_ = String::fromUtf8(value);
  } else if (field == "retry") {
    if (!value.empty() && value.find_first_not_of("0123456789") == std::string::npos) retry_ = std::stoull(value);
  }
}

// HTML §9.2.2 constructor: parse against the settings object's base URL (SyntaxError on failure).
RefPtr<EventSource> EventSource::create(dom::ExecutionContext& context, const String& input,
                                        const EventSourceInit& init, ExceptionState& es) {
  url::URL parsed = url::URL::parse(input.toWellFormed().view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String("Failed to construct 'EventSource': Cannot open an EventSource to '") + input +
                             "'. The URL is invalid.");
    return nullptr;
  }
  RefPtr<EventSource> source = adoptRef(new EventSource(context, parsed, init.withCredentials));
  RefPtr<EventSource> keep = source;
  // "fail the connection": readyState CLOSED, then a simple error event.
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
