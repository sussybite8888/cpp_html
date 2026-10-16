// WebSockets Standard over an in-tree RFC 6455 client (HTTP/1.1 upgrade handshake, framing, masking, fragmentation,
// ping/pong, close handshake, UTF-8 validation) on a raw connection (libcurl CONNECT_ONLY on the network thread,
// or BSD sockets for ws: without libcurl). Dispatches dom::CloseEvent. Owner after wave 0:
// webapi-websocket-eventsource. Wave 0: URL and protocol validation are real; the connection fails (error + close
// events with code 1006) as a task.
#pragma once

#include "url/url.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

enum class BinaryType : uint8_t { Blob, ArrayBuffer };

class WebSocket final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class State : uint16_t { Connecting = 0, Open = 1, Closing = 2, Closed = 3 };
  static RefPtr<WebSocket> create(dom::ExecutionContext&, const String& url, const std::vector<String>& protocols,
                                  ExceptionState&);
  ~WebSocket() override;
  String url() const { return String::fromUtf8(url_.serialize()); }
  State readyState() const { return state_; }
  uint64_t bufferedAmount() const { return bufferedAmount_; }
  String extensions() const { return String::emptyString(); }
  String protocol() const { return protocol_; }
  BinaryType binaryType() const { return binaryType_; }
  void setBinaryType(BinaryType t) { binaryType_ = t; }
  void close(std::optional<unsigned short> code, const std::optional<String>& reason, ExceptionState&);
  void send(const String& data, ExceptionState&);
  void send(ByteSpan data, ExceptionState&);  // ArrayBuffer, ArrayBufferView or Blob bytes
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override {
    return (state_ == State::Connecting || state_ == State::Open) && hasAnyEventListeners();
  }

 private:
  WebSocket(dom::ExecutionContext& context, url::URL u) : context_(&context), url_(std::move(u)) {}
  void failConnection();
  dom::ExecutionContext* context_;
  url::URL url_;
  State state_ = State::Connecting;
  uint64_t bufferedAmount_ = 0;
  String protocol_ = String::emptyString();
  BinaryType binaryType_ = BinaryType::Blob;
};

}  // namespace web::webapi
