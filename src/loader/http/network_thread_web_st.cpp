// html_web's single-threaded build (html_web_st; docs/design/browser.md section 8.1): the NetworkThread contract of
// network_thread.h without threads. A page that is not cross-origin isolated (plain HTTP from another machine) gets no
// SharedArrayBuffer, so this build has no pthreads, no socket proxy client and no blocking call anywhere: everything runs
// on the browser's main thread between the engine's frames.
//
// libcurl runs non-blocking on one curl_multi, as the native network thread does (network_thread.cpp: priority, 6 per
// host, 32 at once; connections, DNS and TLS sessions shared by the multi handle), driven through its event interface
// (curl_multi_socket_action with CURLMOPT_SOCKETFUNCTION and CURLMOPT_TIMERFUNCTION) from browser tasks: when a relay
// message arrives (coalesced through a MessageChannel), when a transfer is submitted and when curl's timer is due
// (setTimeout). A pump stops reading after kPumpMs, so TLS and the sinks never hold the main
// thread long, and the next pump continues; the sinks only post tasks to the engine's event loop, which WebHost::tick
// runs within its own frame budget.
//
// Each TCP connection is a stream of the relay of tools/web/server.mjs (relay.mjs), multiplexed over one WebSocket to the
// page's own origin (ws://<host>/relay, wss:// over https) with the session token. The server resolves the name, applies
// its egress policy to the addresses and connects; flow control is credit based both ways (relay.mjs). curl sees the
// streams through these shims (html_web_st links with --wrap=connect,send,recv,poll,getsockopt):
//   * opensocket callback: a descriptor of Emscripten's socket emulation that is never connected, standing for a stream;
//     the stream's host is the transfer's URL host (curl follows no redirects and uses no proxy here, so the connection a
//     transfer opens is always to its own URL's host; the address curl got from getaddrinfo is a placeholder).
//   * connect: sends OPEN and returns EINPROGRESS; poll reports the stream writable once the server connected, or an
//     error, and getsockopt(SO_ERROR) gives the server's errno, so connect failures, egress refusals (EACCES) and
//     timeouts reach curl as they do natively (CURLE_COULDNT_CONNECT). A name the server could not resolve becomes
//     CURLE_COULDNT_RESOLVE_HOST, as in the threaded build.
//   * send / recv: queue to and read from the stream (EAGAIN when the window is full or nothing has arrived).
//   * poll: readiness from the stream's state; other descriptors go to the real poll.
//   * closesocket callback: CLOSE, which closes the connection on the server.
// cancel() removes the transfer from the multi handle at once: no sink call follows. Timeouts are curl's
// (CURLOPT_TIMEOUT_MS: CURLE_OPERATION_TIMEDOUT), redirects are the loader's, errors are curl's codes and texts.
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__) && defined(CPP_HTML_ENABLE_CURL)

#include <curl/curl.h>
#include <emscripten/emscripten.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>

#include "base/log.h"
#include "loader/http/network_relay_web.h"
#include "loader/http/network_thread.h"

extern "C" {
int __real_connect(int, const struct sockaddr*, socklen_t);
ssize_t __real_send(int, const void*, size_t, int);
ssize_t __real_recv(int, void*, size_t, int);
int __real_poll(struct pollfd*, nfds_t, int);
int __real_getsockopt(int, int, int, void*, socklen_t*);
}

// --- the relay's JavaScript side ----------------------------------------------------------------------------------------
// Module.htmlWebRelay: the WebSocket, the streams (id -> received bytes not yet read, credits, state) and the pump
// scheduling. Stream status bits: 1 connected, 2 readable (bytes or the end), 4 writable, 8 error, 16 ended. Error
// codes are Linux (musl) errno numbers, as the relay protocol carries them; nativeErrno() maps them to Emscripten's
// own (WASI) numbering.
EM_JS(void, relay_js_install, (const char* url), {
  if (Module.htmlWebRelay) return;
  const WINDOW = 1 << 20, MAX_DATA = 1 << 18, CREDIT_STEP = 1 << 18;
  const R = {
    url: UTF8ToString(url), ws: null, state: 0, streams: new Map(), queued: false, timer: null, chan: new MessageChannel(),
    stats: { messages: 0, bytesDown: 0, bytesUp: 0, opened: 0, connects: 0 },
  };
  Module.htmlWebRelay = R;
  R.chan.port1.onmessage = () => { R.queued = false; _html_web_relay_pump(); };
  R.schedule = (ms) => {
    if (ms <= 0) {
      if (!R.queued) { R.queued = true; R.chan.port2.postMessage(0); }
      return;
    }
    if (R.timer !== null) clearTimeout(R.timer);
    R.timer = setTimeout(() => { R.timer = null; _html_web_relay_pump(); }, ms);
  };
  R.head = (type, id, extra) => {
    const m = new Uint8Array(5 + extra);
    m[0] = type;
    new DataView(m.buffer).setUint32(1, id, true);
    return m;
  };
  R.setState = (s) => { R.state = s; _html_web_relay_state(s); };
  R.connect = () => {
    let ws;
    ++R.stats.connects;
    try { ws = new WebSocket(R.url); } catch (e) { R.setState(3); return; }
    ws.binaryType = 'arraybuffer';
    R.ws = ws;
    R.setState(1);
    ws.onopen = () => { if (R.ws === ws) R.setState(2); };
    ws.onerror = () => {};
    ws.onclose = () => {
      if (R.ws !== ws) return;
      R.ws = null;
      for (const s of R.streams.values()) if (!s.ended) { s.ended = true; s.code = 103; }  /* ECONNABORTED */
      R.setState(3);
    };
    ws.onmessage = (e) => R.message(new Uint8Array(e.data));
  };
  R.message = (m) => {
    ++R.stats.messages;
    if (m.length < 5) return;
    const v = new DataView(m.buffer, m.byteOffset, m.byteLength), s = R.streams.get(v.getUint32(1, true));
    if (!s) return;
    if (m[0] === 1) {
      s.connected = true;
      s.peer = (m[5] === 6 ? '[ipv6]' : Array.from(m.subarray(8, 12)).join('.')) + ':' + v.getUint16(6, true);
    } else if (m[0] === 2) {
      if (m.length > 5) { s.queue.push(m.subarray(5)); s.size += m.length - 5; R.stats.bytesDown += m.length - 5; }
    } else if (m[0] === 3) {
      if (m.length >= 9) { s.ended = true; s.code = v.getInt32(5, true); }
    } else if (m[0] === 4) {
      if (m.length >= 9) s.unacked = Math.max(0, s.unacked - v.getUint32(5, true));
    }
    R.schedule(0);
  };
  R.open = (id, host, port) => {
    const s = { queue: [], size: 0, consumed: 0, unacked: 0, connected: false, ended: false, code: 0, peer: null };
    R.streams.set(id, s);
    ++R.stats.opened;
    if (!R.ws || R.ws.readyState !== 1) { s.ended = true; s.code = 100; return; }  /* ENETDOWN */
    const h = new TextEncoder().encode(host), m = R.head(1, id, 2 + h.length);
    m[5] = port & 255;
    m[6] = port >> 8;
    m.set(h, 7);
    R.ws.send(m);
  };
  R.status = (id) => {
    const s = R.streams.get(id);
    if (!s) return 8 | 16;
    const open = R.ws && R.ws.readyState === 1;
    let v = 0;
    if (s.connected) v |= 1;
    if (s.size > 0 || s.ended) v |= 2;
    if (s.connected && open && s.unacked < WINDOW && !(s.ended && s.code)) v |= 4;
    if (s.ended && s.code) v |= 8;
    if (s.ended) v |= 16;
    return v;
  };
  R.send = (id, ptr, len) => {
    const s = R.streams.get(id);
    if (!s) return -9;                                     /* EBADF */
    if (s.ended && s.code) return -(s.code > 0 ? s.code : 32);
    if (!R.ws || R.ws.readyState !== 1) return -32;         /* EPIPE */
    if (!s.connected) return -11;                           /* EAGAIN */
    const n = Math.min(len, WINDOW - s.unacked, MAX_DATA);
    if (n <= 0) return -11;
    const m = R.head(2, id, n);
    m.set(HEAPU8.subarray(ptr, ptr + n), 5);
    R.ws.send(m);
    s.unacked += n;
    R.stats.bytesUp += n;
    return n;
  };
  R.recv = (id, ptr, len, peek) => {
    const s = R.streams.get(id);
    if (!s) return -9;
    if (s.size === 0) {
      if (!s.ended) return -11;
      return s.code === 0 ? 0 : s.code > 0 ? -s.code : -113;  /* EHOSTUNREACH for a name that did not resolve */
    }
    let n = 0, i = 0;
    while (n < len && i < s.queue.length) {
      const c = s.queue[i], k = Math.min(c.length, len - n);
      HEAPU8.set(c.subarray(0, k), ptr + n);
      n += k;
      if (peek) { ++i; continue; }
      if (k === c.length) s.queue.shift(); else s.queue[0] = c.subarray(k);
    }
    if (!peek) {
      s.size -= n;
      s.consumed += n;
      if (s.consumed >= CREDIT_STEP && R.ws && R.ws.readyState === 1) {
        const m = R.head(4, id, 4);
        new DataView(m.buffer).setUint32(5, s.consumed, true);
        R.ws.send(m);
        s.consumed = 0;
      }
    }
    return n;
  };
  R.error = (id) => { const s = R.streams.get(id); return s && s.ended ? s.code : 0; };
  R.close = (id) => {
    if (!R.streams.delete(id)) return;
    if (R.ws && R.ws.readyState === 1) R.ws.send(R.head(3, id, 0));
  };
});
EM_JS(void, relay_js_connect, (), { Module.htmlWebRelay.connect(); });
EM_JS(void, relay_js_schedule, (double ms), { if (Module.htmlWebRelay) Module.htmlWebRelay.schedule(ms); });
EM_JS(void, relay_js_open, (uint32_t id, const char* host, int port), { Module.htmlWebRelay.open(id >>> 0, UTF8ToString(host), port); });
EM_JS(int, relay_js_status, (uint32_t id), { return Module.htmlWebRelay.status(id >>> 0); });
EM_JS(int, relay_js_send, (uint32_t id, const void* data, int length), { return Module.htmlWebRelay.send(id >>> 0, data, length); });
EM_JS(int, relay_js_recv, (uint32_t id, void* data, int length, int peek), { return Module.htmlWebRelay.recv(id >>> 0, data, length, !!peek); });
EM_JS(int, relay_js_error, (uint32_t id), { return Module.htmlWebRelay.error(id >>> 0); });
EM_JS(void, relay_js_close, (uint32_t id), { if (Module.htmlWebRelay) Module.htmlWebRelay.close(id >>> 0); });
EM_JS(char*, relay_js_stats, (), {
  const R = Module.htmlWebRelay;
  if (!R) return stringToNewUTF8('{}');
  const streams = [];
  for (const [id, s] of R.streams) streams.push({ id, size: s.size, connected: s.connected, ended: s.ended, code: s.code, unacked: s.unacked, peer: s.peer });
  return stringToNewUTF8(JSON.stringify(Object.assign({ streams, bufferedAmount: R.ws ? R.ws.bufferedAmount : 0,
                                                        pumpQueued: R.queued, timer: R.timer !== null }, R.stats)));
});

namespace web::loader {

namespace {

constexpr double kPumpMs = 6;           // curl work per pump before it yields to the browser (ms)
constexpr double kBridgeWaitMs = 15000;  // a transfer waits this long for the relay to open
constexpr double kReconnectMs = 3000;    // at most one reconnect attempt this often
constexpr size_t kBuffer = 64 * 1024;
const char* const kCaBundle = "/etc/ssl/cert.pem";  // preloaded from CPP_HTML_WEB_CA_BUNDLE (apps/html_web)

using Bridge = NetworkThread::Bridge;
Bridge g_bridge = Bridge::None;
void (*g_onState)(int) = nullptr;
bool g_installed = false;
double g_lastConnect = -1e18;

// The relay streams curl's sockets stand for, by descriptor.
struct RelaySocket {
  uint32_t id = 0;
  std::string host;
  int port = 0;
  uint64_t opener = 0;  // the transfer that opened it (its connect, its errors)
  bool connectStarted = false;
};
std::unordered_map<int, RelaySocket> g_sockets;
uint32_t g_nextStream = 0;

// The pump's budget: recv stops returning bytes after the deadline (and asks for another pump).
bool g_inPump = false, g_more = false;
double g_deadline = 0;
uint64_t g_pumps = 0;
long g_lastTimeout = -2;
uint64_t g_transfers = 0, g_failures = 0, g_bytes = 0, g_reads = 0;

// A Linux errno number (the relay protocol's, and the JavaScript side's) as this libc's errno (Emscripten numbers them
// as WASI does).
int nativeErrno(int linux) {
  switch (linux) {
    case 1: return EPERM;
    case 5: return EIO;
    case 9: return EBADF;
    case 11: return EAGAIN;
    case 13: return EACCES;
    case 22: return EINVAL;
    case 23: return ENFILE;
    case 24: return EMFILE;
    case 32: return EPIPE;
    case 97: return EAFNOSUPPORT;
    case 98: return EADDRINUSE;
    case 99: return EADDRNOTAVAIL;
    case 100: return ENETDOWN;
    case 101: return ENETUNREACH;
    case 103: return ECONNABORTED;
    case 104: return ECONNRESET;
    case 105: return ENOBUFS;
    case 107: return ENOTCONN;
    case 110: return ETIMEDOUT;
    case 111: return ECONNREFUSED;
    case 112: return EHOSTDOWN;
    case 113: return EHOSTUNREACH;
    default: return EIO;
  }
}

RelaySocket* relaySocket(int fd) {
  auto it = g_sockets.find(fd);
  return it == g_sockets.end() ? nullptr : &it->second;
}

struct Transfer {
  uint64_t id = 0;
  NetRequest request;
  NetSink sink;
  std::string hostKey, host;
  std::string headerBlock;
  bool headersSent = false, resolveFailed = false;
  curl_slist* headerList = nullptr;
  CURL* easy = nullptr;
  double submitted = 0;  // emscripten_get_now() ms
  char error[CURL_ERROR_SIZE] = {};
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

// The URL's host as the relay connects to it: a name, or an address literal without brackets.
std::string hostOf(const std::string& url) {
  std::string out;
  if (CURLU* u = curl_url()) {
    if (curl_url_set(u, CURLUPART_URL, url.c_str(), 0) == CURLUE_OK) {
      char* h = nullptr;
      if (curl_url_get(u, CURLUPART_HOST, &h, 0) == CURLUE_OK && h) out = h;
      curl_free(h);
    }
    curl_url_cleanup(u);
  }
  if (out.size() > 2 && out.front() == '[' && out.back() == ']') out = out.substr(1, out.size() - 2);
  if (size_t zone = out.find('%'); zone != std::string::npos) out.resize(zone);
  return out;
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

curl_socket_t openSocket(void* clientp, curlsocktype purpose, struct curl_sockaddr* a) {
  const Transfer& t = *static_cast<const Transfer*>(clientp);
  if (purpose != CURLSOCKTYPE_IPCXN || (a->socktype & ~(SOCK_CLOEXEC | SOCK_NONBLOCK)) != SOCK_STREAM) return CURL_SOCKET_BAD;
  int port = 0;
  if (a->family == AF_INET) port = ntohs(reinterpret_cast<const sockaddr_in*>(&a->addr)->sin_port);
  else if (a->family == AF_INET6) port = ntohs(reinterpret_cast<const sockaddr_in6*>(&a->addr)->sin6_port);
  if (port <= 0 || t.host.empty()) return CURL_SOCKET_BAD;
  // A descriptor of Emscripten's socket emulation, never connected: the number stands for the relay stream.
  const int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return CURL_SOCKET_BAD;
  RelaySocket s;
  s.id = ++g_nextStream;
  s.host = t.host;
  s.port = port;
  s.opener = t.id;
  g_sockets[fd] = std::move(s);
  return fd;
}

int closeSocket(void*, curl_socket_t fd) {
  if (RelaySocket* s = relaySocket(fd)) {
    relay_js_close(s->id);
    g_sockets.erase(fd);
  }
  return close(fd);
}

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

// The network's state and its pump (NetworkThread::Impl is this).
struct WebNet {
  CURLM* multi = nullptr;
  std::string caBundle;
  uint64_t nextId = 1;
  std::vector<std::unique_ptr<Transfer>> pending;
  std::map<uint64_t, std::unique_ptr<Transfer>> active;
  std::map<std::string, int> perHost;
  std::vector<uint64_t> deferredCancels;  // cancel() during a pump (from a sink): applied after it

  void start(Transfer& t) {
    CURL* e = curl_easy_init();
    t.easy = e;
    const NetRequest& r = t.request;
    curl_easy_setopt(e, CURLOPT_URL, r.url.c_str());
    curl_easy_setopt(e, CURLOPT_PRIVATE, &t);
    curl_easy_setopt(e, CURLOPT_ERRORBUFFER, t.error);
    curl_easy_setopt(e, CURLOPT_FOLLOWLOCATION, 0L);          // redirects are ours (Fetch §4.4)
    curl_easy_setopt(e, CURLOPT_HTTP_CONTENT_DECODING, 0L);    // content decoding is ours (codec)
    curl_easy_setopt(e, CURLOPT_HTTP_TRANSFER_DECODING, 1L);   // chunked framing is curl's
    curl_easy_setopt(e, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(e, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(e, CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));  // no HTTP/2 in this build
    curl_easy_setopt(e, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(e, CURLOPT_TCP_NODELAY, 0L);              // the relay sets it on the server's connection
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
    // The relay (see the top of this file).
    curl_easy_setopt(e, CURLOPT_OPENSOCKETFUNCTION, openSocket);
    curl_easy_setopt(e, CURLOPT_OPENSOCKETDATA, &t);
    curl_easy_setopt(e, CURLOPT_CLOSESOCKETFUNCTION, closeSocket);
    curl_easy_setopt(e, CURLOPT_BUFFERSIZE, static_cast<long>(kBuffer));
    if (!caBundle.empty()) {
      curl_blob blob{caBundle.data(), caBundle.size(), CURL_BLOB_NOCOPY};
      curl_easy_setopt(e, CURLOPT_CAINFO_BLOB, &blob);
    }
    curl_multi_add_handle(multi, e);
    perHost[t.hostKey]++;
  }

  void deliverDone(Transfer& t, int code, const std::string& text) {
    ++g_transfers;
    NetEvent ev;
    ev.kind = NetEvent::Kind::Done;
    ev.curlCode = code;
    ev.text = text;
    if (code != 0) {
      ++g_failures;
      LOG(Warning) << "network: " << t.request.url << ": " << text << (t.error[0] ? std::string(" (") + t.error + ")" : std::string());
    }
    t.sink(std::move(ev));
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
      // The server could not resolve the name: as the threaded build reports it (its getaddrinfo fails there).
      if (code == CURLE_COULDNT_CONNECT && t->resolveFailed) code = CURLE_COULDNT_RESOLVE_HOST;
      deliverDone(*t, static_cast<int>(code), curl_easy_strerror(code));
    }
    curl_easy_cleanup(t->easy);
  }

  // Highest priority first, FIFO within a priority, honouring the per-host and global limits; only while the relay is
  // open. True when a transfer started.
  bool schedule() {
    bool started = false;
    while (g_bridge == Bridge::Open && static_cast<int>(active.size()) < NetworkThread::kMaxActive) {
      auto best = pending.end();
      for (auto it = pending.begin(); it != pending.end(); ++it) {
        auto h = perHost.find((*it)->hostKey);
        if (h != perHost.end() && h->second >= NetworkThread::kMaxPerHost) continue;
        if (best == pending.end() || (*it)->request.priority > (*best)->request.priority) best = it;
      }
      if (best == pending.end()) break;
      std::unique_ptr<Transfer> t = std::move(*best);
      pending.erase(best);
      Transfer& ref = *t;
      active[ref.id] = std::move(t);
      start(ref);
      started = true;
    }
    return started;
  }

  // Transfers that cannot start: no relay, it closed, or it did not open in time.
  void failWaiting(double now) {
    for (auto it = pending.begin(); it != pending.end();) {
      const bool giveUp = g_bridge == Bridge::None || g_bridge == Bridge::Closed ||
                          (g_bridge == Bridge::Connecting && now - (*it)->submitted > kBridgeWaitMs);
      if (!giveUp) { ++it; continue; }
      std::unique_ptr<Transfer> t = std::move(*it);
      it = pending.erase(it);
      deliverDone(*t, CURLE_COULDNT_CONNECT,
                  g_bridge == Bridge::None ? "no network: html_web was opened without its socket relay (run it with node server.mjs)"
                                           : "no network: the socket relay is not reachable");
    }
  }

  bool drainMessages() {
    bool any = false;
    int queued = 0;
    while (CURLMsg* m = curl_multi_info_read(multi, &queued)) {
      if (m->msg != CURLMSG_DONE) continue;
      Transfer* t = nullptr;
      curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, reinterpret_cast<char**>(&t));
      if (t) finish(t->id, m->data.result, true), any = true;
    }
    return any;
  }

  void remove(uint64_t id) {
    pending.erase(std::remove_if(pending.begin(), pending.end(), [&](const auto& p) { return p->id == id; }), pending.end());
    finish(id, CURLE_ABORTED_BY_CALLBACK, false);
  }

  // curl's event interface: the sockets it waits on (CURLMOPT_SOCKETFUNCTION) and its timer (CURLMOPT_TIMERFUNCTION).
  std::map<int, int> watched;  // descriptor -> CURL_POLL_IN / OUT / INOUT
  double timerAt = -1;         // emscripten_get_now() ms when curl wants CURL_SOCKET_TIMEOUT; -1 none

  static int socketCallback(CURL*, curl_socket_t fd, int what, void* user, void*) {
    WebNet& n = *static_cast<WebNet*>(user);
    if (what == CURL_POLL_REMOVE) n.watched.erase(fd);
    else n.watched[fd] = what;
    return 0;
  }
  static int timerCallback(CURLM*, long ms, void* user) {
    WebNet& n = *static_cast<WebNet*>(user);
    n.timerAt = ms < 0 ? -1 : emscripten_get_now() + static_cast<double>(ms);
    if (ms >= 0) relay_js_schedule(static_cast<double>(ms));
    return 0;
  }

  // One pass of curl_multi_socket_action: every watched relay socket whose stream is ready for what curl waits for
  // (level-triggered: bytes still queued are offered again), then the timer when it is due. True when curl was called.
  bool dispatch() {
    bool any = false;
    int running = 0;
    std::vector<std::pair<int, int>> ready;
    for (const auto& [fd, what] : watched) {
      RelaySocket* s = relaySocket(fd);
      if (!s || !s->connectStarted) continue;
      const int st = relay_js_status(s->id);
      int mask = 0;
      if ((what & CURL_POLL_IN) && (st & 2)) mask |= CURL_CSELECT_IN;
      if ((what & CURL_POLL_OUT) && (st & 4)) mask |= CURL_CSELECT_OUT;
      if (st & 8) mask |= CURL_CSELECT_ERR;
      if (mask) ready.emplace_back(fd, mask);
    }
    for (const auto& [fd, mask] : ready) {
      if (!watched.count(fd)) continue;  // an earlier call closed it
      curl_multi_socket_action(multi, fd, mask, &running);
      any = true;
    }
    if (timerAt >= 0 && emscripten_get_now() >= timerAt) {
      timerAt = -1;
      curl_multi_socket_action(multi, CURL_SOCKET_TIMEOUT, 0, &running);
      any = true;
    }
    return any;
  }

  void pump() {
    if (g_inPump) return;
    g_inPump = true;
    ++g_pumps;
    const double now = emscripten_get_now();
    g_deadline = now + kPumpMs;
    g_more = false;
    failWaiting(now);
    schedule();  // curl_multi_add_handle sets the timer to run the new transfers at once
    // A few passes: a call may make another socket ready (a connect sends at once) or start a transfer; a socket whose
    // bytes curl leaves unread is offered once per pass only, so this never spins.
    for (int round = 0; round < 4; ++round) {
      const bool called = dispatch();
      const bool finished = drainMessages();
      const bool started = schedule();
      if (!called && !finished && !started) break;
      if (emscripten_get_now() > g_deadline) { g_more = true; break; }
    }
    g_inPump = false;
    for (uint64_t id : std::exchange(deferredCancels, {})) remove(id);
    g_lastTimeout = timerAt < 0 ? -1 : static_cast<long>(std::max(0.0, timerAt - emscripten_get_now()));
    if (g_more || !deferredCancels.empty()) relay_js_schedule(0);
    else if (!pending.empty() && g_bridge == Bridge::Connecting) relay_js_schedule(timerAt >= 0 ? std::min<double>(g_lastTimeout, 250) : 250);
    else if (timerAt >= 0) relay_js_schedule(static_cast<double>(g_lastTimeout));
  }
};

WebNet* g_impl = nullptr;

void markResolveFailed(uint64_t transfer) {
  if (!g_impl) return;
  auto it = g_impl->active.find(transfer);
  if (it != g_impl->active.end()) it->second->resolveFailed = true;
}

}  // namespace

struct NetworkThread::Impl : WebNet {};

}  // namespace web::loader

using web::loader::g_sockets;
using web::loader::relaySocket;

// --- the socket shims (--wrap) ------------------------------------------------------------------------------------------

extern "C" int __wrap_connect(int fd, const struct sockaddr* address, socklen_t length) {
  web::loader::RelaySocket* s = relaySocket(fd);
  if (!s) return __real_connect(fd, address, length);
  if (s->connectStarted) { errno = EALREADY; return -1; }
  s->connectStarted = true;
  if (web::loader::g_bridge != web::loader::Bridge::Open) { errno = ENETDOWN; return -1; }
  relay_js_open(s->id, s->host.c_str(), s->port);
  errno = EINPROGRESS;
  return -1;
}

extern "C" ssize_t __wrap_send(int fd, const void* data, size_t length, int flags) {
  web::loader::RelaySocket* s = relaySocket(fd);
  if (!s) return __real_send(fd, data, length, flags);
  if (length == 0) return 0;
  const int n = relay_js_send(s->id, data, static_cast<int>(std::min<size_t>(length, 1 << 30)));
  if (n >= 0) return n;
  errno = web::loader::nativeErrno(-n);
  return -1;
}

extern "C" ssize_t __wrap_recv(int fd, void* out, size_t length, int flags) {
  web::loader::RelaySocket* s = relaySocket(fd);
  if (!s) return __real_recv(fd, out, length, flags);
  if (length == 0) return 0;
  const bool peek = flags & MSG_PEEK;
  // Past the pump's budget: nothing more now (a peek, curl's check whether an idle connection is alive, still answers).
  if (!peek && web::loader::g_inPump && emscripten_get_now() > web::loader::g_deadline) {
    web::loader::g_more = true;
    errno = EAGAIN;
    return -1;
  }
  const int n = relay_js_recv(s->id, out, static_cast<int>(std::min<size_t>(length, 1 << 30)), peek ? 1 : 0);
  if (n >= 0) {
    if (n > 0 && !peek) web::loader::g_bytes += static_cast<uint64_t>(n), ++web::loader::g_reads;
    return n;
  }
  errno = web::loader::nativeErrno(-n);
  return -1;
}

extern "C" int __wrap_poll(struct pollfd* fds, nfds_t n, int timeout) {
  if (!fds || n == 0) return __real_poll(fds, n, timeout);
  int ready = 0;
  size_t relayed = 0;
  for (nfds_t i = 0; i < n; ++i) {
    web::loader::RelaySocket* s = relaySocket(fds[i].fd);
    if (!s) continue;
    ++relayed;
    short revents = 0;
    if (s->connectStarted) {
      const int st = relay_js_status(s->id);
      if (st & 2) revents |= fds[i].events & (POLLIN | POLLRDNORM);
      if (st & 4) revents |= fds[i].events & (POLLOUT | POLLWRNORM);
      if (st & 8) revents |= POLLERR;
      if (st & 16) revents |= POLLHUP;
    }
    fds[i].revents = revents;
    if (revents) ++ready;
  }
  if (relayed == 0) return __real_poll(fds, n, timeout);
  if (relayed < n) {
    // Other descriptors in the same set (none in practice: curl's wakeup socketpair is disabled), checked at once: this
    // thread never waits.
    std::vector<struct pollfd> others;
    std::vector<nfds_t> where;
    for (nfds_t i = 0; i < n; ++i)
      if (!relaySocket(fds[i].fd)) others.push_back(fds[i]), where.push_back(i);
    if (__real_poll(others.data(), others.size(), 0) > 0)
      for (size_t k = 0; k < others.size(); ++k) {
        fds[where[k]].revents = others[k].revents;
        if (others[k].revents) ++ready;
      }
  }
  return ready;
}

extern "C" int __wrap_getsockopt(int fd, int level, int name, void* value, socklen_t* length) {
  web::loader::RelaySocket* s = relaySocket(fd);
  if (!s) return __real_getsockopt(fd, level, name, value, length);
  if (level != SOL_SOCKET || name != SO_ERROR) { errno = ENOPROTOOPT; return -1; }
  if (!value || !length || *length < static_cast<socklen_t>(sizeof(int))) { errno = EINVAL; return -1; }
  int code = s->connectStarted ? relay_js_error(s->id) : 0;
  if (code < 0) {  // an EAI_* code: the server could not resolve the name
    web::loader::markResolveFailed(s->opener);
    code = EHOSTUNREACH;
  } else if (code > 0) {
    code = web::loader::nativeErrno(code);
  }
  std::memcpy(value, &code, sizeof code);
  *length = sizeof code;
  return 0;
}

// --- the JavaScript side's calls into the module ------------------------------------------------------------------------

extern "C" EMSCRIPTEN_KEEPALIVE void html_web_relay_pump() {
  if (web::loader::g_impl) web::loader::g_impl->pump();
}

extern "C" EMSCRIPTEN_KEEPALIVE void html_web_relay_state(int state) {
  using web::loader::Bridge;
  if (state < 0 || state > static_cast<int>(Bridge::Closed)) return;
  web::loader::g_bridge = static_cast<Bridge>(state);
  if (state == static_cast<int>(Bridge::Connecting)) web::loader::g_lastConnect = emscripten_get_now();
  if (web::loader::g_onState) web::loader::g_onState(state);
  relay_js_schedule(0);
}

namespace web::loader {

void startRelay(const std::string& url, void (*onState)(int)) {
  NetworkThread::instance();  // the multi handle, before the first state change
  g_onState = onState;
  relay_js_install(url.c_str());
  g_installed = true;
  relay_js_connect();
}

std::string relayStateJson() {
  char* s = relay_js_stats();
  std::string out = s ? s : "{}";
  std::free(s);
  // The pump's own counters, appended to the JavaScript side's object.
  if (out.size() > 2 && out.back() == '}') {
    out.pop_back();
    out += ",\"pumps\":" + std::to_string(g_pumps) + ",\"inPump\":" + (g_inPump ? "true" : "false") +
           ",\"curlTimeoutMs\":" + std::to_string(g_lastTimeout) + "}";
  }
  return out;
}

NetworkThread::NetworkThread() : impl_(std::make_unique<Impl>()) {
  curl_global_init(CURL_GLOBAL_DEFAULT);
  impl_->caBundle = readCaBundle();
  impl_->multi = curl_multi_init();
  curl_multi_setopt(impl_->multi, CURLMOPT_MAX_HOST_CONNECTIONS, static_cast<long>(kMaxPerHost));
  // Below the relay's 64 streams per session; closed connections linger there a moment.
  curl_multi_setopt(impl_->multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 40L);
  curl_multi_setopt(impl_->multi, CURLMOPT_MAXCONNECTS, 32L);
  WebNet* net = impl_.get();
  curl_multi_setopt(impl_->multi, CURLMOPT_SOCKETFUNCTION, WebNet::socketCallback);
  curl_multi_setopt(impl_->multi, CURLMOPT_SOCKETDATA, net);
  curl_multi_setopt(impl_->multi, CURLMOPT_TIMERFUNCTION, WebNet::timerCallback);
  curl_multi_setopt(impl_->multi, CURLMOPT_TIMERDATA, net);
  g_impl = impl_.get();
}

NetworkThread::~NetworkThread() {
  std::vector<uint64_t> ids;
  for (auto& [id, t] : impl_->active) ids.push_back(id);
  for (uint64_t id : ids) impl_->finish(id, CURLE_ABORTED_BY_CALLBACK, false);
  curl_multi_cleanup(impl_->multi);
  g_impl = nullptr;
}

uint64_t NetworkThread::submit(NetRequest request, NetSink sink) {
  auto t = std::make_unique<Transfer>();
  t->hostKey = hostKeyOf(request.url);
  t->host = hostOf(request.url);
  t->request = std::move(request);
  t->sink = std::move(sink);
  t->submitted = emscripten_get_now();
  const uint64_t id = t->id = impl_->nextId++;
  impl_->pending.push_back(std::move(t));
  // A relay that closed (the server restarted, an idle session was evicted) is opened again on demand.
  if (g_installed && g_bridge == Bridge::Closed && emscripten_get_now() - g_lastConnect > kReconnectMs) relay_js_connect();
  relay_js_schedule(0);
  return id;
}

void NetworkThread::cancel(uint64_t id) {
  if (g_inPump) {
    impl_->deferredCancels.push_back(id);
    return;
  }
  impl_->remove(id);
  relay_js_schedule(0);  // a slot may be free for a pending transfer
}

void NetworkThread::setBridgeState(Bridge state) {
  instance();
  g_bridge = state;
  relay_js_schedule(0);
}

NetworkThread::WebStats NetworkThread::webStats() {
  WebStats s;
  Impl& im = *instance().impl_;
  s.workers = 0;  // no threads: one curl_multi on the main thread
  s.pending = static_cast<int>(im.pending.size());
  s.active = static_cast<int>(im.active.size());
  s.sockets = static_cast<int>(g_sockets.size());
  s.transfers = g_transfers;
  s.failures = g_failures;
  s.bytes = g_bytes;
  s.roundTrips = g_reads;
  return s;
}

}  // namespace web::loader

#endif  // __EMSCRIPTEN__ && !__EMSCRIPTEN_PTHREADS__ && CPP_HTML_ENABLE_CURL
