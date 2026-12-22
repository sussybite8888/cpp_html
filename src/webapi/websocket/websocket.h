// WebSockets Standard over an in-tree RFC 6455 client (ws_protocol.h: handshake, framing, masking, fragmentation,
// ping/pong, close handshake, UTF-8 validation; ws_connection.h: the connection thread over libcurl CONNECT_ONLY or BSD
// sockets). WebSocket is an ActiveScriptWrappable while connecting or open (WebSockets §3.1 "garbage collection").
// Owner: webapi-websocket-eventsource.
#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>

#include "dom/execution_context.h"
#include "html/event_handlers.h"
#include "url/url.h"
#include "webapi/websocket/ws_connection.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

enum class BinaryType : uint8_t { Blob, ArrayBuffer };

// IDL `(BufferSource or Blob or USVString)` in IDL order, the form the generated union conversion produces.
using WebSocketSendData = std::variant<Bytes, RefPtr<Blob>, String>;
// IDL `(DOMString or sequence<DOMString>)`; the generated default for `= []` is a null String.
using WebSocketProtocols = std::variant<String, std::vector<String>>;

class WebSocket final : public dom::EventTarget, public dom::ContextDestroyedObserver {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class State : uint16_t { Connecting = 0, Open = 1, Closing = 2, Closed = 3 };
  static RefPtr<WebSocket> create(dom::ExecutionContext&, const String& url, const WebSocketProtocols& protocols, ExceptionState&);
  ~WebSocket() override;
  String url() const { return String::fromUtf8(url_.serialize()); }
  unsigned short readyState() const { return static_cast<unsigned short>(state_); }
  State state() const { return state_; }
  uint64_t bufferedAmount() const { return bufferedAmount_; }
  String extensions() const { return String::emptyString(); }  // none are ever negotiated
  String protocol() const { return protocol_; }
  BinaryType binaryType() const { return binaryType_; }
  void setBinaryType(BinaryType t) { binaryType_ = t; }
  void close(std::optional<unsigned short> code, const std::optional<String>& reason, ExceptionState&);
  void send(const WebSocketSendData& data, ExceptionState&);

  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(open)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(error)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(close)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(message)
  void traceJS(JSTracer& tracer) const override;

  // ActiveScriptWrappable: WebSockets §3.1 keeps the object alive while a connection could still deliver an event the
  // page listens for (CONNECTING: open, message, error, close; OPEN: message, error, close; CLOSING: error, close) or
  // data is still queued to send.
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override;

  void contextDestroyed(dom::ExecutionContext&) override;

  // A native observer of every message delivered (before the event is dispatched): what a C++ host or a test without a
  // JS realm reads, since MessageEvent::data() is a JS value.
  using MessageTap = std::function<void(bool isText, ByteSpan data)>;
  void setMessageTap(MessageTap tap) { tap_ = std::move(tap); }

 private:
  // What the connection thread's sink shares with the main thread: the loop to post to and the object to deliver to.
  struct Link {
    std::mutex mutex;
    EventLoop* loop = nullptr;  // guarded by mutex
    WebSocket* owner = nullptr;  // main thread only
  };
  WebSocket(dom::ExecutionContext& context, url::URL u);
  void start(std::vector<std::string> protocols);
  void failLater();
  void handle(ws::ConnectionEvent&& event);
  void deliverMessage(ws::ConnectionEvent&& event);
  void finish(bool clean, uint16_t code, const std::string& reason, bool error);
  void detach();
  void pumpVirtualTime();
  void expectReply(int milliseconds);
  void passTimeUnderTraffic();
  bool openBudgetSpent() const;

  dom::ExecutionContext* context_;  // null once destroyed
  url::URL url_;
  State state_ = State::Connecting;
  uint64_t bufferedAmount_ = 0;
  String protocol_ = String::emptyString();
  BinaryType binaryType_ = BinaryType::Blob;
  html::EventHandlerMap handlers_;
  std::shared_ptr<Link> link_;
  std::shared_ptr<ws::Connection> connection_;
  MessageTap tap_;
  bool pumping_ = false;
  std::chrono::steady_clock::time_point awaitingUntil_, lastDelivery_;
  std::chrono::steady_clock::duration openPumped_{};  // real time spent holding virtual time while OPEN
  bool finishing_ = false;  // the error and close events are being dispatched: script must not be collected before them
};

}  // namespace web::webapi
