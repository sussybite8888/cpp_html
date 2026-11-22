// Server-sent events (HTML §9.2): EventSource with the incremental text/event-stream parser, reconnection with the
// retry field and the Last-Event-ID header. Owner: webapi-websocket-eventsource.
#pragma once

#include <functional>

#include "dom/execution_context.h"
#include "html/event_handlers.h"
#include "loader/resource_loader.h"
#include "url/url.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

struct EventSourceInit {
  bool withCredentials = false;
};

// HTML §9.2.6 "interpreting an event stream", incremental over UTF-8 bytes. One parser per connection; the last event
// ID string is carried to the next one by seeding it.
class EventStreamParser {
 public:
  struct Event {
    String type;  // "message" when the stream gave none
    String data;
    String lastEventId;
  };
  static constexpr size_t kMaxLineBytes = 8u << 20, kMaxEventBytes = 32u << 20;  // hostile streams: overflow() then
  explicit EventStreamParser(String lastEventId = String::emptyString()) : lastEventId_(std::move(lastEventId)) {}
  // Returns the events completed by this chunk; `retryMs` is set when a retry field was seen.
  std::vector<Event> feed(std::string_view chunk);
  std::optional<uint64_t> retryMs() const { return retry_; }
  const String& lastEventId() const { return lastEventId_; }
  // True between events: nothing buffered, so the stream can be cut here without losing a partial event.
  bool idle() const { return buffer_.empty() && data_.empty() && eventType_.empty() && !skipLF_; }
  bool overflowed() const { return overflow_; }

 private:
  void processLine(std::string_view line, std::vector<Event>& out);
  std::string buffer_;
  bool bomChecked_ = false, skipLF_ = false, overflow_ = false;
  std::string data_, eventType_, idBuffer_;
  bool idSeen_ = false;
  String lastEventId_;
  std::optional<uint64_t> retry_;
};

class EventSource final : public dom::EventTarget, public loader::ResourceClient, public dom::ContextDestroyedObserver {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class State : uint16_t { Connecting = 0, Open = 1, Closed = 2 };
  static constexpr double kDefaultReconnectSeconds = 3.0;  // Chrome's default reconnection time
  static inline size_t rotateBytes = 32u << 20;            // see rotate(); a variable so a test can lower it
  static RefPtr<EventSource> create(dom::ExecutionContext&, const String& url, const EventSourceInit&, ExceptionState&);
  ~EventSource() override;
  String url() const { return String::fromUtf8(url_.serialize()); }
  bool withCredentials() const { return withCredentials_; }
  unsigned short readyState() const { return static_cast<unsigned short>(state_); }
  State state() const { return state_; }
  void close();
  double reconnectSeconds() const { return reconnectSeconds_; }  // observable for tests
  const String& lastEventId() const { return lastEventId_; }
  unsigned rotations() const { return rotations_; }  // streams cut by rotate(), observable for tests

  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(open)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(message)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(error)
  void traceJS(JSTracer& tracer) const override;

  // ActiveScriptWrappable: a connection that is not closed and has a listener may still deliver (HTML §9.2.9).
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return state_ != State::Closed && hasAnyEventListeners(); }

  // A native observer of every message event, before it is dispatched (MessageEvent::data() is a JS value).
  using MessageTap = std::function<void(const EventStreamParser::Event&, const std::string& origin)>;
  void setMessageTap(MessageTap tap) { tap_ = std::move(tap); }

  // loader::ResourceClient
  void responseReceived(loader::Resource&, const loader::ResourceResponse&) override;
  void dataReceived(loader::Resource&, ByteSpan chunk) override;
  void loadFinished(loader::Resource&) override;
  void loadFailed(loader::Resource&, loader::LoadError) override;
  // dom::ContextDestroyedObserver
  void contextDestroyed(dom::ExecutionContext&) override;

 private:
  EventSource(dom::ExecutionContext& context, url::URL u, bool credentials);
  void connect();
  void releaseResource();
  void reestablish();
  void failConnection();
  void rotate();
  void dispatchMessage(const EventStreamParser::Event&);

  dom::ExecutionContext* context_;
  url::URL url_;
  bool withCredentials_;
  State state_ = State::Connecting;
  html::EventHandlerMap handlers_;
  EventStreamParser parser_;
  String lastEventId_ = String::emptyString();
  double reconnectSeconds_ = kDefaultReconnectSeconds;
  RefPtr<loader::Resource> resource_;
  std::string eventOrigin_;
  size_t received_ = 0;
  bool silentReconnect_ = false, rotatePending_ = false;
  unsigned rotations_ = 0;
  TimerId timer_ = 0;
  uint64_t generation_ = 0;
  MessageTap tap_;
};

}  // namespace web::webapi
