// The network thread: one thread running curl_multi (ARCHITECTURE.md §12). It knows nothing about Fetch: it takes
// fully built requests, schedules them (priority first, at most 6 per host, redirects NOT followed, no content
// decoding) and reports the raw header block, body chunks and completion through a per-request sink that runs on the
// network thread. Without CPP_HTML_ENABLE_CURL every request completes at once with an error.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "base/bytes.h"
#include "loader/resource_loader.h"

namespace web::loader {

struct NetRequest {
  std::string url, method = "GET";
  std::vector<std::pair<std::string, std::string>> headers;
  Bytes body;
  bool hasBody = false;
  double timeoutSeconds = 0;  // 0 = none
  Priority priority = Priority::Medium;
};

struct NetEvent {
  enum class Kind : uint8_t { Headers, Data, Done } kind = Kind::Done;
  std::string text;      // Headers: the raw final header block; Done: curl's error string
  std::string data;      // Data: a body chunk (raw, still content-encoded)
  int curlCode = 0;      // Done: CURLcode (0 = success, 28 = timeout); -1 = backend unavailable
  int httpVersion = 0;   // Headers: 10, 11 or 20
};

using NetSink = std::function<void(NetEvent&&)>;

class NetworkThread {
 public:
  static NetworkThread& instance();
  ~NetworkThread();
  // Returns an id for cancel(). `sink` is called on the network thread (or, when libcurl is absent, synchronously).
  uint64_t submit(NetRequest request, NetSink sink);
  // Stops delivery for the transfer; no sink call happens after cancel() returns... except one that is already running.
  void cancel(uint64_t id);
  static constexpr int kMaxPerHost = 6, kMaxActive = 32;
  // Test-only (html_render --replay-server, tools/bench_load.py): when set, every http(s) request is sent to
  // <prefix>/<scheme>/<host[:port]><path?query> instead, a local record/replay server. Responses keep the original
  // URL (the loader never sees the rewrite). Set before the first request; empty turns it off. Native builds only.
  static void setTestReplayPrefix(std::string prefix);
#ifdef __EMSCRIPTEN__
  // html_web (network_thread_web.cpp): the state of Emscripten's socket bridge, the WebSocket to the native proxy
  // (docs/design/browser.md section 8). Set on the main thread from the bridge's callbacks; transfers wait while it
  // connects and fail when there is none or it closed.
  enum class Bridge : uint8_t { None, Connecting, Open, Closed };
  static void setBridgeState(Bridge);
  struct WebStats {
    int workers = 0, active = 0, pending = 0, sockets = 0;
    uint64_t transfers = 0, failures = 0, bytes = 0, roundTrips = 0;
  };
  static WebStats webStats();
#endif

 private:
  NetworkThread();
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::loader
