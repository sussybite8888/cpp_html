// html_web: the browser compiled to WebAssembly (docs/design/browser.md section 8). Built by emscripten only
// (apps/CMakeLists.txt adds the target only then).
//
// Threads: the engine runs on the browser's main thread, driven by emscripten_set_main_loop at requestAnimationFrame
// (WebHost::tick), and paints into <canvas id=canvas> through cpp_canvas's browser backend, which draws with the page's
// own CanvasRenderingContext2D and so only works on that thread. The network (src/loader/http/network_thread_web.cpp)
// and the worker pool run on pthreads. The same sources also build html_web_st (no -pthread, so __EMSCRIPTEN_PTHREADS__
// is not defined), which shell.html loads when the page is not cross-origin isolated (no SharedArrayBuffer: plain HTTP
// from another machine): its network runs on the main thread too (src/loader/http/network_thread_web_st.cpp).
//
// Network: libcurl reaches the network through Emscripten's WebSocket-to-POSIX socket bridge and the socket proxy in
// tools/web/server.mjs (threaded), or through the server's relay (html_web_st). The page URL names the proxy's port and
// the session token (?proxy=<port>&token=<token>); the token goes into the WebSocket URL, and the server refuses any
// connection without it.
//
// This file is the JavaScript side: the exports shell.html calls with the host page's DOM input, the toolbar and the
// state readouts tools/web/test_web.mjs uses, and EM_JS calls back into shell.html for the chrome, cursor and clipboard.
#ifndef __EMSCRIPTEN__
#error "apps/html_web is built with emscripten only (emcmake cmake -S . -B build-web)"
#endif

#include <emscripten/emscripten.h>
#ifdef __EMSCRIPTEN_PTHREADS__
#include <emscripten/posix_socket.h>
#include <emscripten/websocket.h>
#endif

#include <cstdlib>
#include <memory>
#include <optional>
#include <string>

#include "base/json.h"
#include "browser/engine.h"
#include "browser/web/web_bridge.h"
#include "browser/web/web_host.h"
#include "loader/http/network_relay_web.h"
#include "loader/http/network_thread.h"

#if CPP_HTML_ENABLE_JS && __has_include("bindings/bindings.h")
#include "bindings/bindings.h"
#endif

namespace {

using web::browser::WebHost;
using web::loader::NetworkThread;

constexpr double kTaskBudgetMs = 10;  // engine tasks per animation frame before the rendering update

// The page URL's query parameter `name`, or "".
EM_JS(char*, html_web_param, (const char* name), {
  const value = new URLSearchParams(location.search).get(UTF8ToString(name));
  return value === null ? 0 : stringToNewUTF8(value);
});
// The canvas's CSS size and the device pixel ratio when the module starts (shell.html sizes it).
// The socket bridge's origin: tools/web/server.mjs answers WebSocket upgrades on the page's own host and port, as wss://
// when the page came over https://, so the page works under any host name and behind a TLS reverse proxy. The bridge's
// WebSocket is created on the bridge thread (web_bridge.cpp), where the page's scripts cannot rewrite its URL, so the
// module builds it from the page's location itself.
EM_JS(char*, html_web_bridge_origin, (), {
  return stringToNewUTF8((location.protocol === 'https:' ? 'wss://' : 'ws://') + location.host);
});

EM_JS(void, html_web_canvas_size, (int* width, int* height, double* dpr), {
  const c = document.getElementById('canvas');
  HEAP32[width >> 2] = Math.max(1, c.clientWidth | 0);
  HEAP32[height >> 2] = Math.max(1, c.clientHeight | 0);
  HEAPF64[dpr >> 3] = window.devicePixelRatio || 1;
});
EM_JS(void, html_web_chrome, (const char* url, const char* title, int back, int forward, int loading), {
  if (Module.htmlWebChrome) Module.htmlWebChrome(UTF8ToString(url), UTF8ToString(title), !!back, !!forward, !!loading);
});
EM_JS(void, html_web_cursor, (const char* cursor), {
  if (Module.htmlWebCursor) Module.htmlWebCursor(UTF8ToString(cursor));
});
EM_JS(void, html_web_clipboard, (const char* text), {
  if (Module.htmlWebClipboard) Module.htmlWebClipboard(UTF8ToString(text));
});
EM_JS(void, html_web_console, (int level, const char* text), {
  const t = UTF8ToString(text);
  (level >= 2 ? console.error : level >= 1 ? console.warn : console.log)('[page] ' + t);
});
EM_JS(void, html_web_bridge, (int state), {
  if (Module.htmlWebBridge) Module.htmlWebBridge(state);
});

std::string param(const char* name) {
  char* value = html_web_param(name);
  if (!value) return std::string();
  std::string out(value);
  std::free(value);
  return out;
}

class Client final : public web::browser::WebHostClient {
 public:
  int logLevel = 1;
  void chromeChanged(const web::browser::WebChrome& c) override {
    html_web_chrome(c.url.c_str(), c.title.c_str(), c.canGoBack, c.canGoForward, c.loading);
  }
  void cursorChanged(const std::string& cursor) override { html_web_cursor(cursor.c_str()); }
  void clipboardWritten(const std::string& text) override { html_web_clipboard(text.c_str()); }
  void consoleMessage(int level, const std::string& text) override {
    if (level >= logLevel) html_web_console(level, text.c_str());
  }
};

Client g_client;
std::unique_ptr<WebHost> g_host;
NetworkThread::Bridge g_bridge = NetworkThread::Bridge::None;
std::string g_result;  // the string the last export returned (valid until the next call)

void setBridge(NetworkThread::Bridge state) {
  g_bridge = state;
  NetworkThread::setBridgeState(state);
  html_web_bridge(static_cast<int>(state));
}

#ifdef __EMSCRIPTEN_PTHREADS__
// The bridge's WebSocket lives on its own thread (src/browser/web/web_bridge.cpp); its open, close and error events
// come here.
void bridgeStateChanged(int state) {
  setBridge(state == static_cast<int>(NetworkThread::Bridge::Open) ? NetworkThread::Bridge::Open
                                                                     : NetworkThread::Bridge::Closed);
}

// Without web_bridge.cpp's link options, libwebsocket.js keeps the WebSocket on the main thread and reports here.
bool bridgeOpened(int, const EmscriptenWebSocketOpenEvent*, void*) {
  setBridge(NetworkThread::Bridge::Open);
  return true;
}
bool bridgeClosed(int, const EmscriptenWebSocketCloseEvent*, void*) {
  setBridge(NetworkThread::Bridge::Closed);
  return true;
}
bool bridgeFailed(int, const EmscriptenWebSocketErrorEvent*, void*) {
  setBridge(NetworkThread::Bridge::Closed);
  return true;
}
#else
// html_web_st: the relay's WebSocket reports its states here (src/loader/http/network_thread_web_st.cpp).
void relayStateChanged(int state) {
  g_bridge = static_cast<NetworkThread::Bridge>(state);
  html_web_bridge(state);
}
#endif

bool allOf(const std::string& s, const char* allowed) {
  return !s.empty() && s.find_first_not_of(allowed) == std::string::npos;
}

// The socket bridge (the relay in html_web_st) to tools/web/server.mjs on the page's own origin. Without ?proxy= and
// ?token= there is no network: http(s) loads fail with an error page, data:, blob: and about: still work.
void startBridge() {
  const std::string port = param("proxy"), token = param("token");
  if (!allOf(port, "0123456789") || port.size() > 5 ||
      !allOf(token, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")) {
    setBridge(NetworkThread::Bridge::None);
    return;
  }
  char* origin = html_web_bridge_origin();
#ifndef __EMSCRIPTEN_PTHREADS__
  const std::string relay = std::string(origin) + "/relay?token=" + token;
  std::free(origin);
  web::loader::startRelay(relay, relayStateChanged);
#else
  setBridge(NetworkThread::Bridge::Connecting);
  const std::string url = std::string(origin) + "/?token=" + token;
  std::free(origin);
  web::browser::setSocketBridgeStateCallback(bridgeStateChanged);
  const EMSCRIPTEN_WEBSOCKET_T socket = emscripten_init_websocket_to_posix_socket_bridge(url.c_str());
  if (socket <= 0) {
    setBridge(NetworkThread::Bridge::Closed);
  } else if (!web::browser::socketBridgeOnOwnThread()) {
    emscripten_websocket_set_onopen_callback(socket, nullptr, bridgeOpened);
    emscripten_websocket_set_onclose_callback(socket, nullptr, bridgeClosed);
    emscripten_websocket_set_onerror_callback(socket, nullptr, bridgeFailed);
  }
#endif
}

void frame() {
  if (g_host) g_host->tick(kTaskBudgetMs);
}

uint32_t modifiers(int bits) { return static_cast<uint32_t>(bits); }  // shell.html sends browser::Modifier bits

}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE void cpp_html_load_html(const char* markup) {
  if (g_host && markup) g_host->loadHTML(web::String::fromUtf8(markup));
}

EMSCRIPTEN_KEEPALIVE void cpp_html_navigate(const char* address) {
  if (g_host && address) g_host->navigate(address);
}

// 0 back, 1 forward, 2 reload, 3 stop.
EMSCRIPTEN_KEEPALIVE void cpp_html_command(int command) {
  if (!g_host) return;
  switch (command) {
    case 0: g_host->goBack(); break;
    case 1: g_host->goForward(); break;
    case 2: g_host->reload(); break;
    case 3: g_host->stop(); break;
    default: break;
  }
}

EMSCRIPTEN_KEEPALIVE void cpp_html_resize(int cssWidth, int cssHeight, double dpr) {
  if (g_host) g_host->resize(cssWidth, cssHeight, static_cast<float>(dpr));
}

// type: 0 move, 1 down, 2 up, 3 enter, 4 leave (PlatformMouseEvent::Type).
EMSCRIPTEN_KEEPALIVE void cpp_html_mouse(int type, double x, double y, int button, int buttons, int clickCount, int mods) {
  if (!g_host || type < 0 || type > 4) return;
  g_host->mouse(static_cast<web::browser::PlatformMouseEvent::Type>(type), static_cast<float>(x), static_cast<float>(y), button,
                buttons, clickCount, modifiers(mods));
}

EMSCRIPTEN_KEEPALIVE void cpp_html_wheel(double x, double y, double deltaX, double deltaY, int precise, int buttons, int mods) {
  if (g_host) g_host->wheel(static_cast<float>(x), static_cast<float>(y), deltaX, deltaY, precise != 0, buttons, modifiers(mods));
}

EMSCRIPTEN_KEEPALIVE int cpp_html_key(int down, const char* key, const char* code, int repeat, int mods, int location, int composing) {
  if (!g_host || !key || !code) return 0;
  return g_host->key(down != 0, key, code, repeat != 0, modifiers(mods), static_cast<unsigned>(location), composing != 0) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void cpp_html_text(const char* text) {
  if (g_host && text) g_host->text(text);
}

// type: 0 start, 1 update, 2 end (PlatformCompositionEvent::Type).
EMSCRIPTEN_KEEPALIVE void cpp_html_composition(int type, const char* data) {
  if (!g_host || type < 0 || type > 2) return;
  g_host->composition(static_cast<web::browser::PlatformCompositionEvent::Type>(type), data ? data : "");
}

EMSCRIPTEN_KEEPALIVE void cpp_html_paste(const char* text) {
  if (g_host && text) g_host->paste(text);
}

EMSCRIPTEN_KEEPALIVE void cpp_html_focus(int focused) {
  if (g_host) g_host->setFocused(focused != 0);
}

EMSCRIPTEN_KEEPALIVE void cpp_html_active(int active) {
  if (g_host) g_host->setActive(active != 0);
}

// The host's state (WebHost::stateJson) with the network's counters, as JSON.
EMSCRIPTEN_KEEPALIVE const char* cpp_html_state() {
  if (!g_host) return "{}";
  std::optional<web::JsonValue> state = web::JsonValue::parse(g_host->stateJson());
  web::JsonValue o = state ? *state : web::JsonValue::object();
  static const char* const kBridge[] = {"none", "connecting", "open", "closed"};
  o.set("bridge", kBridge[static_cast<int>(g_bridge)]);
#ifdef __EMSCRIPTEN_PTHREADS__
  o.set("build", "threaded");
  if (std::optional<web::JsonValue> thread = web::JsonValue::parse(web::browser::socketBridgeThreadState())) {
    o.set("bridgeThread", *thread);
  }
#else
  o.set("build", "single-threaded");
  if (std::optional<web::JsonValue> relay = web::JsonValue::parse(web::loader::relayStateJson())) o.set("relay", *relay);
#endif
  const NetworkThread::WebStats n = NetworkThread::webStats();
  web::JsonValue net = web::JsonValue::object();
  net.set("workers", n.workers);
  net.set("active", n.active);
  net.set("pending", n.pending);
  net.set("sockets", n.sockets);
  net.set("transfers", static_cast<double>(n.transfers));
  net.set("failures", static_cast<double>(n.failures));
  net.set("bytes", static_cast<double>(n.bytes));
  net.set("recvRoundTrips", static_cast<double>(n.roundTrips));
  o.set("network", std::move(net));
  g_result = o.serialize();
  return g_result.c_str();
}

// The frames rendered since the last call, as a JSON array of {at, tasks, update, damage, raster, blit, total (ms), ...}.
EMSCRIPTEN_KEEPALIVE const char* cpp_html_frames() {
  web::JsonValue a = web::JsonValue::array();
  if (g_host)
    for (const WebHost::FrameRecord& r : g_host->takeFrameRecords()) {
      web::JsonValue f = web::JsonValue::object();
      f.set("at", r.at * 1000.0);
      f.set("tasks", r.tasks);
      f.set("update", r.update);
      f.set("damage", r.damage);
      f.set("raster", r.raster);
      f.set("blit", r.blit);
      f.set("total", r.total);
      f.set("rasterPixels", static_cast<double>(r.rasterPixels));
      f.set("scrollBlit", r.scrollBlit);
      f.set("full", r.full);
      a.push(std::move(f));
    }
  g_result = a.serialize();
  return g_result.c_str();
}

// Runs `script` in the page's main realm; its value as a string, or null when it threw or there is no realm.
EMSCRIPTEN_KEEPALIVE const char* cpp_html_eval(const char* script) {
  if (!g_host || !script) return nullptr;
  std::optional<std::string> value = g_host->evaluate(script);
  if (!value) return nullptr;
  g_result = *value;
  return g_result.c_str();
}

}  // extern "C"

int main() {
  web::browser::initializeEngine();
#if CPP_HTML_ENABLE_JS && __has_include("bindings/bindings.h")
  web::bindings::initialize();
#endif
  if (param("log") == "info") g_client.logLevel = 0;
  web::browser::PageSettings settings;
  int width = 0, height = 0;
  double dpr = 1;
  html_web_canvas_size(&width, &height, &dpr);
  settings.viewportWidth = width;
  settings.viewportHeight = height;
  settings.deviceScaleFactor = static_cast<float>(dpr);
  settings.headless = false;  // scrollbars are painted; the page has focus while the canvas does
  // ?reference=1 (tools/web/test_web.mjs): rendered as html_render --deterministic renders the reference pages (hidden
  // scrollbars, seeded Math.random), so the comparison with its PNGs shows the backend's differences.
  if (param("reference") == "1") settings.headless = settings.deterministic = true;
  startBridge();
  g_host = std::make_unique<WebHost>(settings, &g_client);
  const std::string url = param("url");
  if (!url.empty()) g_host->navigate(url);
  else g_host->loadHTML(web::String::fromUtf8(
      "<!doctype html><title>cpp_html</title><body style=\"font:16px system-ui,sans-serif;margin:40px;color:#202124\">"
      "<h1 style=\"color:#1a73e8;font-weight:500\">cpp_html</h1><p>The browser engine, compiled to WebAssembly. Type an "
      "address above.</p>"));
  emscripten_set_main_loop(frame, 0, 1);
  return 0;
}
