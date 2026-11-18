// html_web's network thread (docs/design/browser.md section 8): the NetworkThread contract of network_thread.h on top of
// Emscripten's WebSocket-to-POSIX socket proxy (-sPROXY_POSIX_SOCKETS). Every socket call is a round trip to the native
// proxy and blocks until it answers; the proxy has no poll() and no non-blocking mode. So where the native network thread
// runs all transfers on one curl_multi, here each active transfer runs curl_easy_perform on a transfer thread of its own
// (kWorkers pthreads, each keeping its easy handle and so its idle connections), and the network thread proper only
// schedules (priority, 6 per host, host affinity for connection reuse), enforces timeouts and stops cancelled transfers
// by shutting their sockets down. The browser's main thread only calls submit() and cancel(), which never wait on the
// network. The bridge's WebSocket lives on a thread of its own (src/browser/web/web_bridge.cpp), so the proxy's replies
// do not wait for the main thread's tasks and frames either.
//
// curl sees the proxied sockets through these shims (html_web links with --wrap=poll,recv,fcntl,getsockname,getpeername):
//   * opensocket / sockopt callbacks: socket() and a blocking connect() through the proxy; curl is told it is connected.
//   * fcntl: O_NONBLOCK and the other flag calls are accepted and ignored for a proxied socket.
//   * poll: a proxied socket is always writable and readable only while read-ahead bytes are buffered. curl reads whenever
//     it expects bytes (Curl_sendrecv does not wait for readiness), so the read blocks until they come; an idle kept-alive
//     connection polls as quiet and is reused.
//   * recv: one round trip fetches up to 64 KB and later reads are served from it (TLS reads a 5-byte record header,
//     then the record).
//   * closesocket callback: shutdown(SHUT_RDWR), which closes the socket in the proxy.
//   * getsockname / getpeername: asked with a 256-byte address, around a length bug of Emscripten's bridge client.
// The single-threaded build (html_web_st, no -pthread) has its own: network_thread_web_st.cpp.
#if defined(__EMSCRIPTEN__) && defined(__EMSCRIPTEN_PTHREADS__) && defined(CPP_HTML_ENABLE_CURL)

#include <curl/curl.h>
#include <emscripten/threading.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>

#include "base/log.h"
#include "base/time.h"
#include "loader/http/network_thread.h"

extern "C" {
int __real_poll(struct pollfd*, nfds_t, int);
ssize_t __real_recv(int, void*, size_t, int);
int __real_fcntl(int, int, ...);
int __real_getsockname(int, struct sockaddr*, socklen_t*);
int __real_getpeername(int, struct sockaddr*, socklen_t*);
}

namespace web::loader {

namespace {

constexpr int kWorkers = 8;               // transfers at once (each blocks a pthread)
constexpr size_t kReadAhead = 64 * 1024;  // bytes one recv round trip may bring
constexpr double kBridgeWait = 15;        // seconds a transfer waits for the socket bridge to open
const char* const kCaBundle = "/etc/ssl/cert.pem";  // preloaded from CPP_HTML_WEB_CA_BUNDLE (apps/html_web)

std::atomic<int> g_bridge{static_cast<int>(NetworkThread::Bridge::None)};
std::atomic<uint64_t> g_transfers{0}, g_failures{0}, g_bytes{0}, g_roundTrips{0};

// --- proxied sockets -----------------------------------------------------------------------------------------------------

struct ProxiedSocket {
  int worker = -1;              // the transfer thread whose connection it is
  std::vector<uint8_t> buffer;  // read-ahead not yet consumed, from `offset`
  size_t offset = 0;
  int flags = O_RDWR;           // what fcntl(F_SETFL) last set
  bool stopped = false;         // shut down by the network thread (cancel, timeout)
};

std::mutex g_socketsMutex;
std::unordered_map<int, ProxiedSocket> g_sockets;

bool isProxied(int fd) {
  std::lock_guard<std::mutex> lock(g_socketsMutex);
  return g_sockets.count(fd) != 0;
}

}  // namespace

}  // namespace web::loader

using web::loader::g_sockets;
using web::loader::g_socketsMutex;

extern "C" int __wrap_poll(struct pollfd* fds, nfds_t n, int timeout) {
  if (!fds || n == 0) return __real_poll(fds, n, timeout);
  int ready = 0;
  size_t proxied = 0;
  {
    std::lock_guard<std::mutex> lock(g_socketsMutex);
    for (nfds_t i = 0; i < n; ++i) {
      auto it = g_sockets.find(fds[i].fd);
      if (it == g_sockets.end()) continue;
      ++proxied;
      short revents = fds[i].events & (POLLOUT | POLLWRNORM);
      if (it->second.offset < it->second.buffer.size()) revents |= fds[i].events & (POLLIN | POLLRDNORM);
      fds[i].revents = revents;
      if (revents) ++ready;
    }
  }
  if (proxied == 0) return __real_poll(fds, n, timeout);
  if (proxied < n) {
    // Other descriptors in the same set (none in practice: curl's wakeup socketpair is disabled) are checked at once.
    std::vector<struct pollfd> others;
    std::vector<nfds_t> where;
    for (nfds_t i = 0; i < n; ++i)
      if (!web::loader::isProxied(fds[i].fd)) others.push_back(fds[i]), where.push_back(i);
    if (__real_poll(others.data(), others.size(), 0) > 0)
      for (size_t k = 0; k < others.size(); ++k) {
        fds[where[k]].revents = others[k].revents;
        if (others[k].revents) ++ready;
      }
  }
  return ready;
}

extern "C" ssize_t __wrap_recv(int fd, void* out, size_t len, int flags) {
  {
    std::lock_guard<std::mutex> lock(g_socketsMutex);
    auto it = g_sockets.find(fd);
    if (it == g_sockets.end()) return __real_recv(fd, out, len, flags);
    if (len == 0) return 0;
    web::loader::ProxiedSocket& s = it->second;
    if (s.offset < s.buffer.size()) {
      const size_t n = std::min(len, s.buffer.size() - s.offset);
      std::memcpy(out, s.buffer.data() + s.offset, n);
      if (!(flags & MSG_PEEK)) s.offset += n;
      if (s.offset == s.buffer.size()) s.buffer.clear(), s.offset = 0;
      return static_cast<ssize_t>(n);
    }
  }
  // Nothing buffered: one round trip for up to kReadAhead bytes; it returns as soon as the peer has sent anything.
  static thread_local std::vector<uint8_t> chunk(web::loader::kReadAhead);
  const ssize_t got = __real_recv(fd, chunk.data(), chunk.size(), flags & ~MSG_PEEK);
  web::loader::g_roundTrips.fetch_add(1, std::memory_order_relaxed);
  if (got <= 0) return got;
  web::loader::g_bytes.fetch_add(static_cast<uint64_t>(got), std::memory_order_relaxed);
  const size_t n = std::min(len, static_cast<size_t>(got));
  std::memcpy(out, chunk.data(), n);
  const size_t keepFrom = (flags & MSG_PEEK) ? 0 : n;
  if (keepFrom < static_cast<size_t>(got)) {
    std::lock_guard<std::mutex> lock(g_socketsMutex);
    auto it = g_sockets.find(fd);
    if (it != g_sockets.end()) it->second.buffer.assign(chunk.data() + keepFrom, chunk.data() + got), it->second.offset = 0;
  }
  return static_cast<ssize_t>(n);
}

extern "C" int __wrap_fcntl(int fd, int cmd, ...) {
  va_list ap;
  va_start(ap, cmd);
  unsigned long arg = va_arg(ap, unsigned long);  // as musl's fcntl reads it: int or pointer, both 32 bits here
  va_end(ap);
  {
    std::lock_guard<std::mutex> lock(g_socketsMutex);
    auto it = g_sockets.find(fd);
    if (it != g_sockets.end()) {
      switch (cmd) {
        case F_GETFL: return it->second.flags;
        case F_SETFL: it->second.flags = static_cast<int>(arg); return 0;  // stays blocking in the proxy (see above)
        case F_GETFD: return FD_CLOEXEC;
        case F_SETFD: return 0;
        default: errno = EINVAL; return -1;
      }
    }
  }
  return __real_fcntl(fd, cmd, arg);
}

// Emscripten's bridge client (system/lib/websocket/websocket_to_posix_socket.c, 6.0.13) sends getsockname and getpeername
// messages of sizeof(d) + *address_len - 256 bytes: with curl's 128-byte sockaddr_storage the length wraps around, the
// message is never sent and the calling thread waits for its reply forever. Asking with 256 bytes makes the message exact.
namespace {
int proxiedName(int (*call)(int, struct sockaddr*, socklen_t*), int fd, struct sockaddr* address, socklen_t* length) {
  if (!length) { errno = EFAULT; return -1; }
  alignas(struct sockaddr_storage) uint8_t full[256] = {};
  socklen_t fullLength = sizeof full;
  const int r = call(fd, reinterpret_cast<struct sockaddr*>(full), &fullLength);
  if (r != 0) return r;
  if (address) std::memcpy(address, full, std::min(*length, fullLength));
  *length = fullLength;
  return 0;
}
}  // namespace

extern "C" int __wrap_getsockname(int fd, struct sockaddr* address, socklen_t* length) {
  if (!web::loader::isProxied(fd)) return __real_getsockname(fd, address, length);
  return proxiedName(__real_getsockname, fd, address, length);
}

extern "C" int __wrap_getpeername(int fd, struct sockaddr* address, socklen_t* length) {
  if (!web::loader::isProxied(fd)) return __real_getpeername(fd, address, length);
  return proxiedName(__real_getpeername, fd, address, length);
}

namespace web::loader {

namespace {

void registerSocket(int fd, int worker) {
  std::lock_guard<std::mutex> lock(g_socketsMutex);
  ProxiedSocket s;
  s.worker = worker;
  g_sockets[fd] = std::move(s);
}

void unregisterSocket(int fd) {
  std::lock_guard<std::mutex> lock(g_socketsMutex);
  g_sockets.erase(fd);
}

// Wakes whatever the worker's sockets block on: a recv returns 0, a send fails. Half shutdowns, so the proxy keeps the
// descriptor until curl closes it (a full one closes it there, and the number could be reused under curl's feet).
void stopWorkerSockets(int worker) {
  std::vector<int> fds;
  {
    std::lock_guard<std::mutex> lock(g_socketsMutex);
    for (auto& [fd, s] : g_sockets)
      if (s.worker == worker && !s.stopped) s.stopped = true, fds.push_back(fd);
  }
  for (int fd : fds) {
    shutdown(fd, SHUT_RD);
    shutdown(fd, SHUT_WR);
  }
}

struct Transfer {
  uint64_t id = 0;
  NetRequest request;
  NetSink sink;
  std::string hostKey;
  std::string headerBlock;
  bool headersSent = false;
  curl_slist* headerList = nullptr;
  CURL* easy = nullptr;
  double submitted = 0, deadline = 0;   // monotonic seconds; deadline 0 = none
  std::atomic<bool> cancelled{false}, timedOut{false};
  bool socketsStopped = false;          // the network thread shut the sockets down (cancel or timeout)
  std::mutex deliver;                   // held while the sink runs: no event follows cancel()'s return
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

void deliver(Transfer& t, NetEvent&& ev) {
  std::lock_guard<std::mutex> lock(t.deliver);
  if (t.cancelled) return;
  t.sink(std::move(ev));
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
  deliver(t, std::move(ev));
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
  if (t.cancelled || t.timedOut) return 0;  // CURLE_WRITE_ERROR ends the transfer
  sendHeaders(t);
  NetEvent ev;
  ev.kind = NetEvent::Kind::Data;
  ev.data.assign(buf, size * n);
  deliver(t, std::move(ev));
  return size * n;
}

int progressCallback(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  const Transfer& t = *static_cast<const Transfer*>(user);
  return t.cancelled || t.timedOut ? 1 : 0;
}

struct Worker {
  int index = 0;
  std::thread thread;
  CURL* easy = nullptr;
  std::unique_ptr<Transfer> current;
  std::string lastHost;  // its easy handle probably holds an idle connection there
  char error[CURL_ERROR_SIZE] = {};
};

curl_socket_t openSocket(void* clientp, curlsocktype purpose, struct curl_sockaddr* a) {
  const Worker& w = *static_cast<const Worker*>(clientp);
  // curl asks for SOCK_STREAM | SOCK_CLOEXEC; the proxied socket is always a plain blocking stream.
  if (purpose != CURLSOCKTYPE_IPCXN || (a->socktype & ~(SOCK_CLOEXEC | SOCK_NONBLOCK)) != SOCK_STREAM) return CURL_SOCKET_BAD;
  const int fd = socket(a->family, SOCK_STREAM, a->protocol);
  g_roundTrips.fetch_add(2, std::memory_order_relaxed);
  if (fd < 0) return CURL_SOCKET_BAD;
  registerSocket(fd, w.index);
  if (connect(fd, &a->addr, a->addrlen) != 0) {
    const int error = errno;
    unregisterSocket(fd);
    shutdown(fd, SHUT_RDWR);
    errno = error;
    return CURL_SOCKET_BAD;
  }
  return fd;
}

int socketOptions(void*, curl_socket_t, curlsocktype) { return CURL_SOCKOPT_ALREADY_CONNECTED; }

int closeSocket(void*, curl_socket_t fd) {
  unregisterSocket(fd);
  shutdown(fd, SHUT_RDWR);
  return 0;
}

std::mutex g_shareLocks[CURL_LOCK_DATA_LAST];
void shareLock(CURL*, curl_lock_data data, curl_lock_access, void*) { g_shareLocks[data].lock(); }
void shareUnlock(CURL*, curl_lock_data data, void*) { g_shareLocks[data].unlock(); }

std::string readCaBundle() {
  std::string pem;
  if (FILE* f = std::fopen(kCaBundle, "rb")) {
    char buf[16384];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) pem.append(buf, n);
    std::fclose(f);
  }
  return pem;
}

}  // namespace

struct NetworkThread::Impl {
  std::mutex mutex;
  std::condition_variable work, manage;  // transfer threads wait on `work`, the network thread on `manage`
  std::vector<std::unique_ptr<Transfer>> pending;
  std::map<std::string, int> perHost;
  std::vector<std::unique_ptr<Worker>> workers;
  std::vector<bool> idle;
  std::thread manager;
  bool stop = false;
  uint64_t nextId = 1;
  CURLSH* share = nullptr;
  std::string caBundle;

  static NetworkThread::Bridge bridge() { return static_cast<NetworkThread::Bridge>(g_bridge.load()); }

  // The pending transfer `w` should run next (lock held): the highest priority, oldest first, within the per-host limit;
  // at that priority one for the host `w` last talked to, and none another idle worker has a connection for.
  std::vector<std::unique_ptr<Transfer>>::iterator pick(const Worker& w) {
    auto best = pending.end();
    for (auto it = pending.begin(); it != pending.end(); ++it) {
      auto h = perHost.find((*it)->hostKey);
      if (h != perHost.end() && h->second >= NetworkThread::kMaxPerHost) continue;
      const Transfer& t = **it;
      if (t.hostKey != w.lastHost) {
        bool otherHasIt = false;
        for (const auto& v : workers)
          if (v.get() != &w && idle[v->index] && v->lastHost == t.hostKey) otherHasIt = true;
        if (otherHasIt) continue;
      }
      if (best == pending.end() || t.request.priority > (*best)->request.priority ||
          (t.request.priority == (*best)->request.priority && t.hostKey == w.lastHost && (*best)->hostKey != w.lastHost))
        best = it;
    }
    return best;
  }

  void setOptions(Worker& w, Transfer& t) {
    CURL* e = w.easy;
    curl_easy_reset(e);  // keeps the handle's connections, DNS and session caches
    t.easy = e;
    const NetRequest& r = t.request;
    curl_easy_setopt(e, CURLOPT_URL, r.url.c_str());
    curl_easy_setopt(e, CURLOPT_PRIVATE, &t);
    w.error[0] = 0;
    curl_easy_setopt(e, CURLOPT_ERRORBUFFER, w.error);
    curl_easy_setopt(e, CURLOPT_FOLLOWLOCATION, 0L);          // redirects are ours (Fetch §4.4)
    curl_easy_setopt(e, CURLOPT_HTTP_CONTENT_DECODING, 0L);    // content decoding is ours (codec)
    curl_easy_setopt(e, CURLOPT_HTTP_TRANSFER_DECODING, 1L);   // chunked framing is curl's
    curl_easy_setopt(e, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(e, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(e, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));  // no HTTP/2 in this build
    curl_easy_setopt(e, CURLOPT_PROTOCOLS_STR, "http,https");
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
    curl_easy_setopt(e, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(e, CURLOPT_XFERINFOFUNCTION, progressCallback);
    curl_easy_setopt(e, CURLOPT_XFERINFODATA, &t);
    // The socket proxy (see the top of this file).
    curl_easy_setopt(e, CURLOPT_OPENSOCKETFUNCTION, openSocket);
    curl_easy_setopt(e, CURLOPT_OPENSOCKETDATA, &w);
    curl_easy_setopt(e, CURLOPT_SOCKOPTFUNCTION, socketOptions);
    curl_easy_setopt(e, CURLOPT_CLOSESOCKETFUNCTION, closeSocket);
    curl_easy_setopt(e, CURLOPT_SHARE, share);
    curl_easy_setopt(e, CURLOPT_BUFFERSIZE, static_cast<long>(kReadAhead));
    if (!caBundle.empty()) {
      curl_blob blob{caBundle.data(), caBundle.size(), CURL_BLOB_NOCOPY};
      curl_easy_setopt(e, CURLOPT_CAINFO_BLOB, &blob);
    }
  }

  void run(Worker& w, Transfer& t) {
    setOptions(w, t);
    const CURLcode code = curl_easy_perform(w.easy);
    g_transfers.fetch_add(1, std::memory_order_relaxed);
    if (t.cancelled) return;
    NetEvent ev;
    ev.kind = NetEvent::Kind::Done;
    if (t.timedOut) {
      ev.curlCode = CURLE_OPERATION_TIMEDOUT;
      ev.text = curl_easy_strerror(CURLE_OPERATION_TIMEDOUT);
    } else {
      if (code == CURLE_OK) sendHeaders(t);
      ev.curlCode = static_cast<int>(code);
      ev.text = curl_easy_strerror(code);
    }
    if (ev.curlCode != 0) {
      g_failures.fetch_add(1, std::memory_order_relaxed);
      LOG(Warning) << "network: " << t.request.url << ": " << ev.text << (w.error[0] ? std::string(" (") + w.error + ")" : std::string());
    }
    deliver(t, std::move(ev));
  }

  void workerLoop(Worker& w) {
    w.easy = curl_easy_init();
    std::unique_lock<std::mutex> lock(mutex);
    for (;;) {
      idle[w.index] = true;
      auto it = pending.end();
      work.wait(lock, [&] {
        if (stop) return true;
        if (bridge() != NetworkThread::Bridge::Open) return false;
        it = pick(w);
        return it != pending.end();
      });
      if (stop) break;
      idle[w.index] = false;
      w.current = std::move(*it);
      pending.erase(it);
      Transfer& t = *w.current;
      perHost[t.hostKey]++;
      if (t.request.timeoutSeconds > 0) t.deadline = monotonicNow() + t.request.timeoutSeconds;
      manage.notify_one();
      lock.unlock();
      run(w, t);
      lock.lock();
      if (--perHost[t.hostKey] <= 0) perHost.erase(t.hostKey);
      w.lastHost = t.hostKey;
      w.current.reset();
      work.notify_all();  // a host below its limit again, or this worker's host
    }
    lock.unlock();
    curl_easy_cleanup(w.easy);
  }

  // The network thread: transfers that cannot start (no bridge, or it never opened), timeouts, cancelled transfers.
  void managerLoop() {
    std::unique_lock<std::mutex> lock(mutex);
    while (!stop) {
      const double now = monotonicNow();
      const NetworkThread::Bridge b = bridge();
      std::vector<std::unique_ptr<Transfer>> failed;
      for (auto it = pending.begin(); it != pending.end();) {
        const bool give_up = b == NetworkThread::Bridge::None || b == NetworkThread::Bridge::Closed ||
                             (b == NetworkThread::Bridge::Connecting && now - (*it)->submitted > kBridgeWait);
        if (give_up) failed.push_back(std::move(*it)), it = pending.erase(it);
        else ++it;
      }
      std::vector<int> stopWorkers;
      for (const auto& w : workers) {
        Transfer* t = w->current.get();
        if (!t || t->socketsStopped) continue;
        if (t->deadline > 0 && now > t->deadline) t->timedOut = true;
        if (t->timedOut || t->cancelled) t->socketsStopped = true, stopWorkers.push_back(w->index);
      }
      lock.unlock();
      for (auto& t : failed) {
        NetEvent ev;
        ev.kind = NetEvent::Kind::Done;
        ev.curlCode = CURLE_COULDNT_CONNECT;
        ev.text = b == NetworkThread::Bridge::None ? "no network: html_web was opened without its socket proxy (run it with node server.mjs)"
                                                   : "no network: the socket proxy is not reachable";
        g_failures.fetch_add(1, std::memory_order_relaxed);
        deliver(*t, std::move(ev));
      }
      failed.clear();
      for (int w : stopWorkers) stopWorkerSockets(w);
      lock.lock();
      manage.wait_for(lock, std::chrono::milliseconds(100));
    }
  }
};

NetworkThread::NetworkThread() : impl_(std::make_unique<Impl>()) {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  Impl& im = *impl_;
  im.caBundle = readCaBundle();
  im.share = curl_share_init();
  curl_share_setopt(im.share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
  curl_share_setopt(im.share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
  curl_share_setopt(im.share, CURLSHOPT_LOCKFUNC, shareLock);
  curl_share_setopt(im.share, CURLSHOPT_UNLOCKFUNC, shareUnlock);
  im.idle.assign(kWorkers, true);
  for (int i = 0; i < kWorkers; ++i) {
    auto w = std::make_unique<Worker>();
    w->index = i;
    im.workers.push_back(std::move(w));
  }
  for (auto& w : im.workers) {
    Worker* raw = w.get();
    raw->thread = std::thread([this, raw] { impl_->workerLoop(*raw); });
  }
  im.manager = std::thread([this] { impl_->managerLoop(); });
}

NetworkThread::~NetworkThread() {
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->stop = true;
  }
  impl_->work.notify_all();
  impl_->manage.notify_all();
  for (auto& w : impl_->workers) {
    if (w->current) {
      w->current->cancelled = true;
      stopWorkerSockets(w->index);
    }
    if (w->thread.joinable()) w->thread.join();
  }
  if (impl_->manager.joinable()) impl_->manager.join();
  curl_share_cleanup(impl_->share);
}

uint64_t NetworkThread::submit(NetRequest request, NetSink sink) {
  auto t = std::make_unique<Transfer>();
  t->hostKey = hostKeyOf(request.url);
  t->request = std::move(request);
  t->sink = std::move(sink);
  t->submitted = monotonicNow();
  uint64_t id;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    id = t->id = impl_->nextId++;
    impl_->pending.push_back(std::move(t));
  }
  impl_->work.notify_all();
  impl_->manage.notify_one();
  return id;
}

void NetworkThread::cancel(uint64_t id) {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  auto& pending = impl_->pending;
  auto it = std::find_if(pending.begin(), pending.end(), [&](const auto& p) { return p->id == id; });
  if (it != pending.end()) {
    pending.erase(it);
    return;
  }
  for (auto& w : impl_->workers)
    if (w->current && w->current->id == id) {
      std::lock_guard<std::mutex> deliverLock(w->current->deliver);  // waits for a sink call in progress
      w->current->cancelled = true;
      impl_->manage.notify_one();  // the network thread shuts its sockets down
      return;
    }
}

void NetworkThread::setBridgeState(Bridge state) {
  g_bridge = static_cast<int>(state);
  Impl& im = *instance().impl_;
  {
    std::lock_guard<std::mutex> lock(im.mutex);  // a waiter cannot miss the change between its check and its wait
  }
  im.work.notify_all();
  im.manage.notify_one();
}

NetworkThread::WebStats NetworkThread::webStats() {
  WebStats s;
  Impl& im = *instance().impl_;
  {
    std::lock_guard<std::mutex> lock(im.mutex);
    s.workers = static_cast<int>(im.workers.size());
    s.pending = static_cast<int>(im.pending.size());
    for (const auto& w : im.workers) s.active += w->current ? 1 : 0;
  }
  {
    std::lock_guard<std::mutex> lock(g_socketsMutex);
    s.sockets = static_cast<int>(g_sockets.size());
  }
  s.transfers = g_transfers.load();
  s.failures = g_failures.load();
  s.bytes = g_bytes.load();
  s.roundTrips = g_roundTrips.load();
  return s;
}

}  // namespace web::loader

#endif  // __EMSCRIPTEN__ && __EMSCRIPTEN_PTHREADS__ && CPP_HTML_ENABLE_CURL
