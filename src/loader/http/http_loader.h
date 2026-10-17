// HttpLoad: one http(s) fetch from request to completion, implementing the parts of the Fetch Standard
// (https://fetch.spec.whatwg.org) the renderer needs on top of the network thread: main fetch checks (§4.1: mixed
// content, request mode / response tainting), HTTP-network-or-cache fetch (§4.6: default headers, credentials,
// cookies, cache modes, conditional requests), CORS-preflight fetch (§4.8), HTTP-redirect fetch (§4.4), and content
// decoding. Everything except the transfer itself runs on the thread that owns the dispatcher (the main thread).
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <optional>

#include "loader/cookie_jar.h"
#include "loader/http/content_decoder.h"
#include "loader/http/cors.h"
#include "loader/http/http_cache.h"
#include "loader/http/network_thread.h"

namespace web::loader {

// The stores a load reads and writes. A ResourceFetcher owns one set per Page; the pointers must outlive every load
// started with them (loads are cancelled first).
struct HttpContext {
  CookieJar* cookies = nullptr;
  HttpCache* cache = nullptr;
  PreflightCache* preflight = nullptr;
  FetchPolicy* policy = nullptr;
  // Process-wide stores used when nothing else is installed (LoaderBackend::loadHttp without a Scope).
  static HttpContext& processDefault();
  static HttpContext& current();  // innermost Scope on this thread, else processDefault()
  class Scope {
   public:
    explicit Scope(HttpContext& ctx);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
   private:
    HttpContext* previous_;
  };
};

// Thread-safe: hands `task` to the thread that consumes HttpLoad events (EventLoop::postCrossThread, or a local queue).
using HttpDispatcher = std::function<void(std::function<void()>)>;

// Called on the dispatcher thread, in order: onResponse, onData*, then exactly one of onFinish / onFail (never after cancel()).
struct HttpLoadEvents {
  std::function<void(const ResourceResponse&)> onResponse;
  std::function<void(ByteSpan)> onData;  // decoded body bytes
  // A redirect is about to be followed; return false to abort the load with LoadError::Cancelled.
  std::function<bool(const url::URL& next, const ResourceResponse& redirectResponse)> onRedirect;
  std::function<void(const ResourceResponse& final)> onFinish;  // final carries endTime and encodedBodySize
  std::function<void(LoadError)> onFail;
};

class HttpLoad : public std::enable_shared_from_this<HttpLoad> {
 public:
  static constexpr int kMaxRedirects = 20;                   // Fetch §4.4 step 7
  static constexpr int64_t kMaxBodyBytes = int64_t(1) << 30;  // refuse bodies beyond 1 GiB
  static std::shared_ptr<HttpLoad> start(ResourceRequest request, HttpContext ctx, HttpDispatcher dispatch, HttpLoadEvents events);
  ~HttpLoad();
  // Dispatcher thread only. After it returns no event is delivered.
  void cancel();

 private:
  struct Shared {
    std::mutex mutex;
    bool dead = false;
    HttpDispatcher dispatch;
  };
  enum class Phase : uint8_t { None, Preflight, Main };
  enum class Tainting : uint8_t { Basic, Cors, Opaque };
  HttpLoad() = default;
  void post(std::function<void()> task);
  static void postTo(const std::shared_ptr<Shared>& shared, std::function<void()> task);
  void begin();
  void hop();
  bool applyMixedContent();
  void classify();
  void buildHeaders();
  std::string serializedOrigin() const;
  void sendPreflight(const std::vector<std::string>& unsafe);
  void sendMain();
  void submit(NetRequest request, Phase phase);
  void onNet(uint64_t serial, NetEvent& ev);
  void onHeaders(const NetEvent& ev);
  void onData(const NetEvent& ev);
  void onDone(const NetEvent& ev);
  void beginResponse(bool fromCache);
  void emitDecoded(ByteSpan data);
  void sendResponse();
  void finalize();
  void serveStored(const StoredResponse& stored);
  void followRedirect();
  void fail(LoadError error);

  ResourceRequest req_;
  HttpContext ctx_;
  std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
  HttpLoadEvents ev_;
  ResourceResponse resp_;
  bool cancelled_ = false, done_ = false;
  // Fetch request state that outlives a hop.
  int redirectCount_ = 0;
  bool tainted_ = false, crossSiteChain_ = false;
  double startTime_ = 0;
  // Per-hop state.
  Tainting tainting_ = Tainting::Basic;
  bool includeCreds_ = false, sameOrigin_ = true, navigation_ = false;
  SiteContext siteContext_ = SiteContext::SameSite;
  url::URL initiator_;
  HttpHeaders sent_;  // request headers as sent (Vary matching, preflight, tests)
  Phase phase_ = Phase::None;
  uint64_t serial_ = 0, netId_ = 0;
  std::vector<std::string> preflightUnsafe_;
  int status_ = 0;
  std::string statusText_;
  HttpHeaders respHeaders_;
  bool redirectPending_ = false, dropBody_ = false, responseSent_ = false, noSniff_ = false;
  std::unique_ptr<ContentDecoder> decoder_;
  int64_t encodedBytes_ = 0, decodedBytes_ = 0;
  bool collect_ = false;
  Bytes collected_;
  std::optional<StoredResponse> stale_, pendingStored_;
  double reqTime_ = 0, respTime_ = 0;
};

}  // namespace web::loader
