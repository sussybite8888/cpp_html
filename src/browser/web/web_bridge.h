// The socket bridge's WebSocket on a thread of its own (web_bridge.cpp; docs/design/browser.md section 8.1). html_web
// only: the functions exist in the threaded emscripten build (-pthread), not in the single-threaded html_web_st.
#pragma once

#include <string>

namespace web::browser {

// Called on the main thread with NetworkThread::Bridge::Open (2) when the bridge's WebSocket opens, Closed (3) when it
// closes or fails. Set before emscripten_init_websocket_to_posix_socket_bridge.
void setSocketBridgeStateCallback(void (*onState)(int));
// Whether the bridge client's WebSocket went to the bridge thread: html_web was linked with the --wrap options of
// web_bridge.cpp. Otherwise libwebsocket.js keeps it on the main thread and its own callbacks report the state.
bool socketBridgeOnOwnThread();
// Counters of the bridge thread, as a JSON object (cpp_html_state's "bridgeThread").
std::string socketBridgeThreadState();

}  // namespace web::browser
