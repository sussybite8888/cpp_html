#include "loader/http/network_thread.h"

#include <algorithm>
#include <map>

#if defined(CPP_HTML_ENABLE_CURL) && !defined(__EMSCRIPTEN__)
#include <curl/curl.h>
#endif

namespace web::loader {

namespace {
std::string& replayPrefix() {
  static std::string prefix;
  return prefix;
}
}  // namespace

void NetworkThread::setTestReplayPrefix(std::string prefix) { replayPrefix() = std::move(prefix); }

// html_web (emscripten) runs its transfers on blocking sockets through the socket proxy: network_thread_web.cpp.
#if defined(CPP_HTML_ENABLE_CURL) && !defined(__EMSCRIPTEN__)

namespace {

struct Transfer {
  uint64_t id = 0;
  NetRequest request;
  NetSink sink;
  std::string hostKey;
  CURL* easy = nullptr;
  curl_slist* headerList = nullptr;
  std::string headerBlock;
  bool headersSent = false;
  long httpVersion = 0;
  ~Transfer() {
    if (headerList) curl_slist_free_all(headerList);
  }
};

std::string hostKeyOf(const std::string& url) {
  size_t s = url.find("://");
  if (s == std::string::npos) return url;
  size_t e = url.find_first_of("/?#", s + 3);
  return url.substr(0, e == std::string::npos ? std::string::npos : e);
}

void sendHeaders(Transfer& t) {
  if (t.headersSent) return;
  t.headersSent = true;
  NetEvent ev;
  ev.kind = NetEvent::Kind::Headers;
  ev.text = t.headerBlock;
  long v = 0;
  curl_easy_getinfo(t.easy, CURLINFO_HTTP_VERSION, &v);
  ev.httpVersion = v == CURL_HTTP_VERSION_2_0 ? 20 : v == CURL_HTTP_VERSION_1_0 ? 10 : 11;
  t.sink(std::move(ev));
}

size_t headerCallback(char* buf, size_t size, size_t n, void* user) {
  Transfer& t = *static_cast<Transfer*>(user);
  std::string line(buf, size * n);
  if (line.compare(0, 5, "HTTP/") == 0) t.headerBlock.clear();  // a new response (1xx, then the final one)
  t.headerBlock += line;
  return size * n;
}

size_t writeCallback(char* buf, size_t size, size_t n, void* user) {
  Transfer& t = *static_cast<Transfer*>(user);
  sendHeaders(t);
  NetEvent ev;
  ev.kind = NetEvent::Kind::Data;
  ev.data.assign(buf, size * n);
  t.sink(std::move(ev));
  return size * n;
}

}  // namespace

struct NetworkThread::Impl {
  std::mutex mutex;
  std::vector<std::unique_ptr<Transfer>> incoming;
  std::vector<uint64_t> cancels;
  bool stop = false;
  uint64_t nextId = 1;
  CURLM* multi = nullptr;
  std::thread thread;
  // Owned by the network thread:
  std::vector<std::unique_ptr<Transfer>> pending;
  std::map<uint64_t, std::unique_ptr<Transfer>> active;
  std::map<std::string, int> perHost;

  void start(Transfer& t) {
    CURL* e = curl_easy_init();
    t.easy = e;
    const NetRequest& r = t.request;
    std::string url = r.url;
    if (const std::string& prefix = replayPrefix(); !prefix.empty()) {
      if (size_t s = url.find("://"); s != std::string::npos) url = prefix + "/" + url.substr(0, s) + "/" + url.substr(s + 3);
    }
    curl_easy_setopt(e, CURLOPT_URL, url.c_str());
    curl_easy_setopt(e, CURLOPT_PRIVATE, &t);
    curl_easy_setopt(e, CURLOPT_FOLLOWLOCATION, 0L);          // redirects are ours (Fetch §4.4)
    curl_easy_setopt(e, CURLOPT_HTTP_CONTENT_DECODING, 0L);    // content decoding is ours (codec)
    curl_easy_setopt(e, CURLOPT_HTTP_TRANSFER_DECODING, 1L);   // chunked framing is curl's
    curl_easy_setopt(e, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(e, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(e, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_2TLS));
    curl_easy_setopt(e, CURLOPT_PIPEWAIT, 1L);
    curl_easy_setopt(e, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(e, CURLOPT_NOPROXY, "localhost,127.0.0.1,::1");  // Chrome bypasses proxies for loopback
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(e, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(e, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    if (r.timeoutSeconds > 0) curl_easy_setopt(e, CURLOPT_TIMEOUT_MS, static_cast<long>(std::max(1.0, r.timeoutSeconds * 1000.0)));
    if (r.method == "HEAD") {
      curl_easy_setopt(e, CURLOPT_NOBODY, 1L);
    } else if (r.hasBody || r.method == "POST") {
      curl_easy_setopt(e, CURLOPT_POST, 1L);
      curl_easy_setopt(e, CURLOPT_POSTFIELDS, r.body.empty() ? "" : reinterpret_cast<const char*>(r.body.data()));
      curl_easy_setopt(e, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(r.body.size()));
    }
    if (r.method != "GET" && r.method != "HEAD" && r.method != "POST") curl_easy_setopt(e, CURLOPT_CUSTOMREQUEST, r.method.c_str());
    else if (r.method == "HEAD") curl_easy_setopt(e, CURLOPT_CUSTOMREQUEST, "HEAD");
    bool haveContentType = false;
    for (const auto& [n, v] : r.headers) {
      if (n == "content-type") haveContentType = true;
      t.headerList = curl_slist_append(t.headerList, (v.empty() ? n + ";" : n + ": " + v).c_str());
    }
    t.headerList = curl_slist_append(t.headerList, "Expect:");  // never send 100-continue handshakes
    if (!haveContentType) t.headerList = curl_slist_append(t.headerList, "Content-Type:");  // curl's POST default
    curl_easy_setopt(e, CURLOPT_HTTPHEADER, t.headerList);
    curl_easy_setopt(e, CURLOPT_HEADERFUNCTION, headerCallback);
    curl_easy_setopt(e, CURLOPT_HEADERDATA, &t);
    curl_easy_setopt(e, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(e, CURLOPT_WRITEDATA, &t);
    curl_multi_add_handle(multi, e);
    perHost[t.hostKey]++;
  }

  void finish(uint64_t id, CURLcode code, bool deliver) {
    auto it = active.find(id);
    if (it == active.end()) return;
    std::unique_ptr<Transfer> t = std::move(it->second);
    active.erase(it);
    curl_multi_remove_handle(multi, t->easy);
    if (--perHost[t->hostKey] <= 0) perHost.erase(t->hostKey);
    if (deliver) {
      if (code == CURLE_OK) sendHeaders(*t);
      NetEvent ev;
      ev.kind = NetEvent::Kind::Done;
      ev.curlCode = static_cast<int>(code);
      ev.text = curl_easy_strerror(code);
      t->sink(std::move(ev));
    }
    curl_easy_cleanup(t->easy);
  }

  // Highest priority first, FIFO within a priority, honouring the per-host and global limits.
  void schedule() {
    while (static_cast<int>(active.size()) < NetworkThread::kMaxActive) {
      auto best = pending.end();
      for (auto it = pending.begin(); it != pending.end(); ++it) {
        auto h = perHost.find((*it)->hostKey);
        if (h != perHost.end() && h->second >= NetworkThread::kMaxPerHost) continue;
        if (best == pending.end() || (*it)->request.priority > (*best)->request.priority) best = it;
      }
      if (best == pending.end()) return;
      std::unique_ptr<Transfer> t = std::move(*best);
      pending.erase(best);
      Transfer& ref = *t;
      active[ref.id] = std::move(t);
      start(ref);
    }
  }

  void run() {
    while (true) {
      std::vector<std::unique_ptr<Transfer>> in;
      std::vector<uint64_t> cancelled;
      {
        std::lock_guard<std::mutex> lock(mutex);
        if (stop) break;
        in.swap(incoming);
        cancelled.swap(cancels);
      }
      for (auto& t : in) pending.push_back(std::move(t));
      for (uint64_t id : cancelled) {
        finish(id, CURLE_ABORTED_BY_CALLBACK, false);
        pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const auto& p) { return p->id == id; }), pending.end());
      }
      schedule();
      int running = 0;
      curl_multi_perform(multi, &running);
      int queued = 0;
      while (CURLMsg* m = curl_multi_info_read(multi, &queued)) {
        if (m->msg != CURLMSG_DONE) continue;
        Transfer* t = nullptr;
        curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, reinterpret_cast<char**>(&t));
        if (t) finish(t->id, m->data.result, true);
      }
      schedule();
      curl_multi_poll(multi, nullptr, 0, active.empty() && pending.empty() ? 3600000 : 200, nullptr);
    }
    std::vector<uint64_t> ids;
    for (auto& [id, t] : active) ids.push_back(id);
    for (uint64_t id : ids) finish(id, CURLE_ABORTED_BY_CALLBACK, false);
  }
};

NetworkThread::NetworkThread() : impl_(std::make_unique<Impl>()) {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  impl_->multi = curl_multi_init();
  curl_multi_setopt(impl_->multi, CURLMOPT_MAX_HOST_CONNECTIONS, static_cast<long>(kMaxPerHost));
  curl_multi_setopt(impl_->multi, CURLMOPT_PIPELINING, static_cast<long>(CURLPIPE_MULTIPLEX));
  impl_->thread = std::thread([this] { impl_->run(); });
}

NetworkThread::~NetworkThread() {
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->stop = true;
  }
  curl_multi_wakeup(impl_->multi);
  if (impl_->thread.joinable()) impl_->thread.join();
  curl_multi_cleanup(impl_->multi);
}

uint64_t NetworkThread::submit(NetRequest request, NetSink sink) {
  auto t = std::make_unique<Transfer>();
  t->hostKey = hostKeyOf(request.url);
  t->request = std::move(request);
  t->sink = std::move(sink);
  uint64_t id;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    id = t->id = impl_->nextId++;
    impl_->incoming.push_back(std::move(t));
  }
  curl_multi_wakeup(impl_->multi);
  return id;
}

void NetworkThread::cancel(uint64_t id) {
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->cancels.push_back(id);
    impl_->incoming.erase(std::remove_if(impl_->incoming.begin(), impl_->incoming.end(), [&](const auto& p) { return p->id == id; }), impl_->incoming.end());
  }
  curl_multi_wakeup(impl_->multi);
}

#elif !defined(CPP_HTML_ENABLE_CURL)

struct NetworkThread::Impl {
  uint64_t nextId = 1;
};
NetworkThread::NetworkThread() : impl_(std::make_unique<Impl>()) {}
NetworkThread::~NetworkThread() = default;
uint64_t NetworkThread::submit(NetRequest, NetSink sink) {
  NetEvent ev;
  ev.kind = NetEvent::Kind::Done;
  ev.curlCode = -1;
  ev.text = "built without libcurl";
  sink(std::move(ev));
  return impl_->nextId++;
}
void NetworkThread::cancel(uint64_t) {}

#endif

NetworkThread& NetworkThread::instance() {
  static NetworkThread thread;
  return thread;
}

}  // namespace web::loader
