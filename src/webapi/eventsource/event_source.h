// Server-sent events (HTML §9.2): EventSource with the streaming text/event-stream parser, reconnection with
// retry and lastEventId. Owner after wave 0: webapi-websocket-eventsource. Wave 0: the event-stream parser is
// real (HTML §9.2.6, fed by tests); the connection fails as a task (error event, readyState CLOSED).
#pragma once

#include "url/url.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

struct EventSourceInit {
  bool withCredentials = false;
};

// HTML §9.2.6 "interpreting an event stream", incremental over UTF-8 bytes.
class EventStreamParser {
 public:
  struct Event {
    String type;  // "message" when the stream gave none
    String data;
    String lastEventId;
  };
  // Returns the events completed by this chunk; `retryMs` is set when a retry field was seen.
  std::vector<Event> feed(std::string_view chunk);
  std::optional<uint64_t> retryMs() const { return retry_; }
  const String& lastEventId() const { return lastEventId_; }

 private:
  void processLine(const std::string& line, std::vector<Event>& out);
  std::string buffer_;
  bool bomChecked_ = false;
  std::string data_, eventType_;
  bool dataSeen_ = false;
  String lastEventId_ = String::emptyString();
  std::optional<uint64_t> retry_;
};

class EventSource final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class State : uint16_t { Connecting = 0, Open = 1, Closed = 2 };
  static RefPtr<EventSource> create(dom::ExecutionContext&, const String& url, const EventSourceInit&, ExceptionState&);
  ~EventSource() override;
  String url() const { return String::fromUtf8(url_.serialize()); }
  bool withCredentials() const { return withCredentials_; }
  State readyState() const { return state_; }
  void close() { state_ = State::Closed; }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return state_ != State::Closed && hasAnyEventListeners(); }

 private:
  EventSource(dom::ExecutionContext& context, url::URL u, bool credentials)
      : context_(&context), url_(std::move(u)), withCredentials_(credentials) {}
  dom::ExecutionContext* context_;
  url::URL url_;
  bool withCredentials_;
  State state_ = State::Connecting;
  EventStreamParser parser_;
};

}  // namespace web::webapi
