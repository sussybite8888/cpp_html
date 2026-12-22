// One WebSocket connection on a thread of its own: connect (libcurl CURLOPT_CONNECT_ONLY with curl_easy_send/recv, TLS
// for wss; plain BSD sockets for ws: when libcurl is absent), the opening handshake, framing, ping/pong and the closing
// handshake of RFC 6455 §7. The DOM object (websocket.h) talks to it only through this class: calls from the main
// thread queue work and wake the thread; the thread reports through a sink that runs on the connection thread (the
// DOM side forwards each event to its event loop). docs/design/webapi.md §1 row websocket.
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "webapi/websocket/ws_protocol.h"

namespace web::webapi::ws {

struct Target {
  std::string host;  // without brackets for an IPv6 literal
  uint16_t port = 80;
  bool tls = false;
};

// A connected byte stream, non-blocking after connect().
class Transport {
 public:
  enum class Result : uint8_t { Ok, WouldBlock, Closed, Error };
  virtual ~Transport() = default;
  virtual bool connect(const Target& target, int timeoutMs, std::string& error) = 0;
  virtual Result read(uint8_t* buffer, size_t capacity, size_t& count) = 0;
  virtual Result write(const uint8_t* data, size_t length, size_t& count) = 0;
  virtual int pollFd() const = 0;
  virtual void close() = 0;
};
std::unique_ptr<Transport> makeSocketTransport();  // BSD sockets, ws: only
std::unique_ptr<Transport> makeCurlTransport();    // null without libcurl

struct ConnectionEvent {
  enum class Kind : uint8_t { Open, Text, Binary, Sent, Closing, Closed } kind = Kind::Closed;
  Bytes data;                            // Text (UTF-8) and Binary payloads
  std::string text;                      // Open: the subprotocol; Closed: the close reason
  std::vector<std::string> setCookies;   // Open
  uint64_t sentBytes = 0;                // Sent: payload bytes of data messages written to the network
  uint16_t code = 0;                     // Closed: 1005 when the peer sent no code, 1006 when abnormal
  bool clean = false;                    // Closed: both Close frames were exchanged
  bool error = false;                    // Closed: "fail the WebSocket connection" (an error event precedes close)
};

struct TestHooks {
  std::atomic<double> closeTimeoutSeconds{2.0};  // §7.1.4 how long to wait for the server's Close frame
  std::atomic<bool> forceSockets{false};         // use BSD sockets for ws: even when libcurl is available
  // Real time an open socket may hold virtual time back, over its whole life (websocket.cpp pumpVirtualTime).
  std::atomic<double> openPumpSeconds{1.0};
  // Flood control: cost of delivered but not yet dispatched messages before the thread stops reading.
  std::atomic<size_t> maxUnconsumed{1u << 20};
  std::atomic<size_t> peakUnconsumed{0}, peakOutput{0};  // observed maxima, for the flood tests
};
TestHooks& testHooks();

class Connection : public std::enable_shared_from_this<Connection> {
 public:
  using Sink = std::function<void(ConnectionEvent&&)>;
  struct Options {
    Target target;
    HandshakeRequest request;  // key is filled in by start() when empty
    Sink sink;
  };
  // False where threads cannot run (html_web's single-threaded build): the connection then fails at once.
  static bool available();
  // Starts the thread. The sink is called until abort() or the Closed event.
  static std::shared_ptr<Connection> start(Options options);
  ~Connection();

  // Main thread. Queue a data message (text or binary) / a Close frame (code 0: no body).
  void send(Opcode opcode, Bytes payload);
  void close(uint16_t code, std::string reason);
  // Drops the connection: a Close frame with 1001 is sent when the connection is open, the sink is silenced.
  void abort();
  // The DOM side took one delivered message of `bytes` payload: lets the thread read on (flow control).
  void consumed(size_t bytes);
  // What a queued message costs besides its payload (the event and its task), so that empty messages throttle too.
  static constexpr size_t kMessageOverhead = 256;

 private:
  struct Queued {
    Opcode opcode;
    Bytes payload;
  };
  explicit Connection(Options options);
  void run();
  void wake();
  friend struct Runner;
  Options options_;
  std::mutex mutex_;
  std::deque<Queued> queue_;
  std::atomic<bool> aborted_{false};
  std::atomic<size_t> unconsumed_{0};
  int wake_[2] = {-1, -1};
};

}  // namespace web::webapi::ws
