// The socket bridge's WebSocket on a thread of its own (docs/design/browser.md section 8.1).
//
// Emscripten's bridge client (system/lib/websocket/websocket_to_posix_socket.c, linked by -sPROXY_POSIX_SOCKETS)
// creates its WebSocket with libwebsocket.js, whose functions all run on the browser's main thread: every socket call of
// a transfer thread waits for the main thread to run the proxied send, and its reply for the main thread to deliver the
// message event. The engine runs on the main thread, so the network stood still while a script ran or a frame painted.
// html_web links the client with --wrap for the three WebSocket calls it makes (emscripten_websocket_new, its onmessage
// registration and emscripten_websocket_send_binary); these keep the WebSocket in a pthread that does nothing else. A
// send is proxied to that thread, which is idle and runs it at once; replies arrive in its event loop, where the client's
// handler hands them to the waiting transfer thread (a futex wake). Open, close and error reach the main thread.
#include "web_bridge.h"

#include <emscripten.h>
#include <emscripten/console.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#include <emscripten/websocket.h>
#include <pthread.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr EMSCRIPTEN_WEBSOCKET_T kBridgeSocket = 1;  // the one WebSocket the client asks for

struct Bridge {
  std::string url;
  pthread_t thread{};
  std::atomic<bool> started{false};
  em_websocket_message_callback_func onMessage = nullptr;
  void* userData = nullptr;
  void (*onState)(int) = nullptr;  // html_web: on the main thread
  std::atomic<int> events[4] = {0, 0, 0, 0};  // created, opened, closed, failed
  std::atomic<uint64_t> messages{0}, sends{0};
};

Bridge& bridge() {
  static Bridge b;
  return b;
}

}  // namespace

// In the bridge thread's worker: its own WebSocket, events into the module.
EM_JS(void, html_web_bridge_open, (const char* url), {
  const ws = new WebSocket(UTF8ToString(url));
  ws.binaryType = 'arraybuffer';
  globalThis.htmlWebBridgeSocket = ws;
  ws.onopen = () => _html_web_bridge_event(1);
  ws.onclose = (e) => _html_web_bridge_event(e.code === 1000 ? 2 : 1000 + e.code);
  ws.onerror = () => _html_web_bridge_event(4);
  ws.onmessage = (e) => {
    const bytes = new Uint8Array(e.data);
    const p = _malloc(Math.max(1, bytes.length));
    HEAPU8.set(bytes, p);
    _html_web_bridge_message(p, bytes.length);
    _free(p);
  };
});

EM_JS(void, html_web_bridge_send, (const void* data, uint32_t length), {
  const ws = globalThis.htmlWebBridgeSocket;
  if (ws && ws.readyState === 1) ws.send(HEAPU8.slice(data, data + length));  // a copy: shared memory cannot be sent
});

extern "C" {

EMSCRIPTEN_KEEPALIVE void html_web_bridge_message(uint8_t* data, uint32_t length) {
  Bridge& b = bridge();
  ++b.messages;
  if (!b.onMessage) return;
  EmscriptenWebSocketMessageEvent event{kBridgeSocket, data, length, false};
  b.onMessage(0, &event, b.userData);  // libwebsocket.js passes 0 as the event type too
}

// 1 open, 2 closed, 4 failed, 1000 + code: closed with that code.
EMSCRIPTEN_KEEPALIVE void html_web_bridge_event(int event) {
  Bridge& b = bridge();
  ++b.events[event == 1 ? 1 : event == 4 ? 3 : 2];
  const int state = event == 1 ? 2 : 3;  // NetworkThread::Bridge::Open / Closed
  if (b.onState) emscripten_async_run_in_main_runtime_thread(EM_FUNC_SIG_VI, b.onState, state);
}

// The client's calls (-Wl,--wrap in apps/html_web/CMakeLists.txt).
EMSCRIPTEN_WEBSOCKET_T __wrap_emscripten_websocket_new(EmscriptenWebSocketCreateAttributes* attributes) {
  Bridge& b = bridge();
  if (!attributes || !attributes->url || b.started.exchange(true)) return 0;  // one bridge per module
  b.url = attributes->url;
  auto main = [](void*) -> void* {
    ++bridge().events[0];
    html_web_bridge_open(bridge().url.c_str());
    emscripten_runtime_keepalive_push();  // returning keeps the worker and its event loop alive
    return nullptr;
  };
  if (int error = pthread_create(&b.thread, nullptr, main, nullptr)) {
    emscripten_errf("socket bridge: no thread (%d)", error);
    return 0;
  }
  return kBridgeSocket;
}

EMSCRIPTEN_RESULT __wrap_emscripten_websocket_set_onmessage_callback_on_thread(EMSCRIPTEN_WEBSOCKET_T socket, void* userData,
                                                                              em_websocket_message_callback_func callback,
                                                                              pthread_t) {
  if (socket != kBridgeSocket) return EMSCRIPTEN_RESULT_INVALID_TARGET;
  bridge().userData = userData;
  bridge().onMessage = callback;
  return EMSCRIPTEN_RESULT_SUCCESS;
}

EMSCRIPTEN_RESULT __wrap_emscripten_websocket_send_binary(EMSCRIPTEN_WEBSOCKET_T socket, void* data, uint32_t length) {
  Bridge& b = bridge();
  if (socket != kBridgeSocket || !b.started) return EMSCRIPTEN_RESULT_INVALID_TARGET;
  ++b.sends;
  struct Send {
    const void* data;
    uint32_t length;
  } send{data, length};
  auto run = [](void* arg) {
    auto* s = static_cast<Send*>(arg);
    html_web_bridge_send(s->data, s->length);
  };
  if (pthread_equal(pthread_self(), b.thread)) run(&send);
  else if (!emscripten_proxy_sync(emscripten_proxy_get_system_queue(), b.thread, run, &send)) return EMSCRIPTEN_RESULT_FAILED;
  return EMSCRIPTEN_RESULT_SUCCESS;
}

}  // extern "C"

namespace html_web {

void setBridgeStateCallback(void (*onState)(int)) { bridge().onState = onState; }

std::string bridgeThreadState() {
  const Bridge& b = bridge();
  return "{\"started\":" + std::to_string(b.started ? 1 : 0) + ",\"running\":" + std::to_string(b.events[0].load()) +
         ",\"opened\":" + std::to_string(b.events[1].load()) + ",\"closed\":" + std::to_string(b.events[2].load()) +
         ",\"failed\":" + std::to_string(b.events[3].load()) + ",\"messages\":" + std::to_string(b.messages.load()) +
         ",\"sends\":" + std::to_string(b.sends.load()) + "}";
}

}  // namespace html_web
