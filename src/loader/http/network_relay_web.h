// html_web's single-threaded build (html_web_st; docs/design/browser.md section 8.1): its network runs on the page's
// main thread through the socket relay of tools/web/server.mjs (relay.mjs). network_thread_web_st.cpp implements this.
#pragma once

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)

#include <string>

namespace web::loader {

// Opens the relay's WebSocket at `url` (ws:// or wss://, the page's own host, /relay?token=...). `onState` is called with
// the NetworkThread::Bridge value whenever the relay's state changes. Without a call, http(s) loads fail at once.
void startRelay(const std::string& url, void (*onState)(int));
// Counters of the relay, as a JSON object (cpp_html_state's "relay").
std::string relayStateJson();

}  // namespace web::loader

#endif
