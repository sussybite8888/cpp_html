// HTML §9.2 server-sent events: the stream parser (§9.2.6) and EventSource (§9.2.2-§9.2.5). Owner:
// webapi-websocket-eventsource.
#include "webapi/eventsource/event_source.h"

#include <algorithm>

#include "base/event_loop.h"
#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/events/ui_events.h"
#include "webapi/websocket/ws_script_data.h"

namespace web::webapi {

// --- §9.2.6 the parser ------------------------------------------------------------------------------------------------

// Lines end at CR, LF or CRLF; a CR at the end of a chunk is a complete line and sets skipLF_ so that an LF opening the
// next chunk is part of the same CRLF. A leading UTF-8 byte order mark is dropped. Invalid UTF-8 decodes to U+FFFD.
std::vector<EventStreamParser::Event> EventStreamParser::feed(std::string_view chunk) {
  std::vector<Event> out;
  if (overflow_) return out;
  buffer_.append(chunk);
  if (!bomChecked_) {
    static constexpr std::string_view kBom = "\xEF\xBB\xBF";
    if (buffer_.size() < 3 && kBom.substr(0, buffer_.size()) == buffer_) return out;  // might still become a BOM
    if (buffer_.compare(0, 3, kBom) == 0) buffer_.erase(0, 3);
    bomChecked_ = true;
  }
  size_t start = 0;
  while (start < buffer_.size()) {
    if (skipLF_) {
      skipLF_ = false;
      if (buffer_[start] == '\n') {
        ++start;
        continue;
      }
    }
    size_t end = buffer_.find_first_of("\r\n", start);
    if (end == std::string::npos) break;
    processLine(std::string_view(buffer_).substr(start, end - start), out);
    if (buffer_[end] == '\r') {
      if (end + 1 < buffer_.size() && buffer_[end + 1] == '\n') ++end;
      else if (end + 1 == buffer_.size()) skipLF_ = true;
    }
    start = end + 1;
  }
  buffer_.erase(0, start);
  if (buffer_.size() > kMaxLineBytes || data_.size() > kMaxEventBytes) overflow_ = true;
  return out;
}

void EventStreamParser::processLine(std::string_view line, std::vector<Event>& out) {
  if (line.empty()) {  // §9.2.6 "dispatch the event": the last event ID commits even when there is no data
    if (idSeen_) lastEventId_ = String::fromUtf8(idBuffer_);
    idSeen_ = false;
    if (!data_.empty()) {
      data_.pop_back();  // the trailing U+000A
      Event e;
      e.type = eventType_.empty() ? String("message") : String::fromUtf8(eventType_);
      e.data = String::fromUtf8(data_);
      e.lastEventId = lastEventId_;
      out.push_back(std::move(e));
    }
    data_.clear();
    eventType_.clear();
    return;
  }
  if (line[0] == ':') return;  // a comment
  size_t colon = line.find(':');
  std::string_view field = line.substr(0, colon), value;
  if (colon != std::string_view::npos) {
    value = line.substr(colon + 1);
    if (!value.empty() && value[0] == ' ') value.remove_prefix(1);
  }
  if (field == "event") {
    eventType_.assign(value);
  } else if (field == "data") {
    data_.append(value);
    data_.push_back('\n');
  } else if (field == "id") {
    if (value.find('\0') == std::string_view::npos) {  // a NUL makes the field ignored
      idBuffer_.assign(value);
      idSeen_ = true;
    }
  } else if (field == "retry") {  // only ASCII digits are a time; huge values saturate
    if (!value.empty() && std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; })) {
      uint64_t ms = 0;
      for (char c : value) ms = std::min<uint64_t>(ms * 10 + static_cast<uint64_t>(c - '0'), uint64_t{1} << 40);
      retry_ = ms;
    }
  }
}

// --- EventSource ---------------------------------------------------------------------------------------------------------

EventSource::EventSource(dom::ExecutionContext& context, url::URL u, bool credentials)
    : context_(&context), url_(std::move(u)), withCredentials_(credentials) {
  context.addContextDestroyedObserver(this);
}

EventSource::~EventSource() {
  if (context_) context_->removeContextDestroyedObserver(this);
  releaseResource();
}

// §9.2.2 constructor.
RefPtr<EventSource> EventSource::create(dom::ExecutionContext& context, const String& input, const EventSourceInit& init,
                                        ExceptionState& es) {
  url::URL parsed = url::URL::parse(input.view(), &context.baseURL());
  if (!parsed.isValid()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String::fromUtf8("Failed to construct 'EventSource': Cannot parse url '" + input.toUtf8() + "'."));
    return nullptr;
  }
  RefPtr<EventSource> source = adoptRef(new EventSource(context, std::move(parsed), init.withCredentials));
  source->connect();
  return source;
}

void EventSource::traceJS(JSTracer& tracer) const {
  dom::EventTarget::traceJS(tracer);
  handlers_.trace(tracer);
}

void EventSource::releaseResource() {
  if (!resource_) return;
  RefPtr<loader::Resource> r = std::move(resource_);
  r->removeClient(this);
  if (r->clientCount() == 0) r->cancel();
}

void EventSource::contextDestroyed(dom::ExecutionContext&) {
  context_ = nullptr;
  state_ = State::Closed;
  releaseResource();
}

// §9.2.3 close().
void EventSource::close() {
  state_ = State::Closed;
  ++generation_;
  if (timer_ && context_) context_->eventLoop().cancelTimer(timer_);
  timer_ = 0;
  releaseResource();
}

// §9.2.2 steps 11-12 "request": a CORS-mode GET that bypasses the cache, with the Last-Event-ID header after a reconnect.
void EventSource::connect() {
  if (state_ == State::Closed || !context_) return;
  ++generation_;
  loader::ResourceRequest r;
  r.url = url_;
  r.method = "GET";
  r.headers.set("accept", "text/event-stream");
  if (!lastEventId_.isEmpty()) r.headers.set("last-event-id", lastEventId_.toUtf8());
  r.type = loader::ResourceType::EventSource;
  r.mode = loader::RequestMode::Cors;
  r.credentials = withCredentials_ ? loader::CredentialsMode::Include : loader::CredentialsMode::SameOrigin;
  r.cache = loader::CacheMode::NoStore;
  r.redirect = loader::RedirectMode::Follow;
  r.origin = context_->origin();
  r.referrer = context_->url();
  received_ = 0;
  rotatePending_ = false;
  parser_ = EventStreamParser(lastEventId_);
  resource_ = context_->fetcher().fetch(r, this);
}

// §9.2.2 "reestablish the connection": CONNECTING, an error event, then a new request after the reconnection time.
void EventSource::reestablish() {
  if (state_ == State::Closed || !context_) return;
  RefPtr<EventSource> keep(this);
  releaseResource();
  state_ = State::Connecting;
  dispatchSimpleEvent(AtomicString("error"));
  if (state_ != State::Connecting || !context_) return;  // a handler closed it
  uint64_t generation = ++generation_;
  timer_ = context_->eventLoop().postDelayedTask(
      TaskSource::Networking, reconnectSeconds_,
      [keep, generation] {
        keep->timer_ = 0;
        if (keep->state_ == State::Connecting && keep->generation_ == generation) keep->connect();
      },
      &context_->taskGroup());
}

// §9.2.2 "fail the connection": CLOSED and an error event; nothing reconnects.
void EventSource::failConnection() {
  if (state_ == State::Closed) return;
  RefPtr<EventSource> keep(this);
  close();
  dispatchSimpleEvent(AtomicString("error"));
}

// §9.2.2 "when the user agent... announce the connection" after the response checks of "processResponse": status 200 and
// Content-Type text/event-stream, else the connection fails.
void EventSource::responseReceived(loader::Resource& res, const loader::ResourceResponse& response) {
  if (&res != resource_.get() || state_ == State::Closed) return;
  RefPtr<EventSource> keep(this);
  std::string contentType = response.headers.get("content-type").value_or(response.mimeType);
  auto mime = loader::parseMimeType(contentType);
  if ((response.status != 200 && response.status != 0) || !mime || mime->essence() != "text/event-stream") return failConnection();
  eventOrigin_ = response.url.origin();
  state_ = State::Open;
  if (silentReconnect_) {
    silentReconnect_ = false;
    return;
  }
  dispatchSimpleEvent(AtomicString("open"));
}

void EventSource::dataReceived(loader::Resource& res, ByteSpan chunk) {
  if (&res != resource_.get() || state_ != State::Open) return;
  RefPtr<EventSource> keep(this);
  uint64_t generation = generation_;
  std::vector<EventStreamParser::Event> events = parser_.feed(std::string_view(reinterpret_cast<const char*>(chunk.data()), chunk.size()));
  received_ += chunk.size();
  if (parser_.retryMs()) reconnectSeconds_ = static_cast<double>(*parser_.retryMs()) / 1000.0;  // §9.2.6 field "retry"
  for (const EventStreamParser::Event& e : events) {
    if (state_ != State::Open || generation_ != generation) return;  // a handler closed the source
    lastEventId_ = e.lastEventId;
    dispatchMessage(e);
  }
  lastEventId_ = parser_.lastEventId();  // an id field committed by an event without data
  if (state_ != State::Open || generation_ != generation) return;
  if (parser_.overflowed()) return failConnection();
  if (received_ >= rotateBytes && parser_.idle() && !rotatePending_) {
    rotatePending_ = true;
    context_->eventLoop().postTask(TaskSource::Networking, [keep, generation] { if (keep->generation_ == generation) keep->rotate(); }, &context_->taskGroup());
  }
}

// The fetcher keeps every byte of a response until it ends, which an endless event stream never does. Past rotateBytes,
// between two events, the stream is cut and resumed with Last-Event-ID, without the error event a real drop would give
// (deviation: servers that ignore Last-Event-ID repeat or skip events across the cut).
void EventSource::rotate() {
  if (state_ != State::Open) return;
  releaseResource();
  ++rotations_;
  silentReconnect_ = true;
  connect();
}

void EventSource::dispatchMessage(const EventStreamParser::Event& e) {
  if (tap_) tap_(e, eventOrigin_);
  dom::MessageEvent::Init init;
  init.origin = String::fromUtf8(eventOrigin_);
  init.lastEventId = e.lastEventId;
  if (context_) init.data = makeMessageData(*context_, MessageDataKind::String, e.data, nullptr);
  dispatchEvent(*makeRef<dom::MessageEvent>(AtomicString(e.type.toUtf8().c_str()), init));
}

// The stream ended: §9.2.2 "when the connection ends" reestablishes it.
void EventSource::loadFinished(loader::Resource& res) {
  if (&res != resource_.get()) return;
  reestablish();
}

void EventSource::loadFailed(loader::Resource& res, loader::LoadError error) {
  if (&res != resource_.get() || error == loader::LoadError::Cancelled) return;
  using E = loader::LoadError;
  // CORS, policy and URL failures are final (§9.2.2: "fail the connection"); other network errors reconnect.
  if (error == E::CorsError || error == E::Blocked || error == E::InvalidURL || error == E::NotFound) return failConnection();
  reestablish();
}

}  // namespace web::webapi
