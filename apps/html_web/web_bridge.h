// The socket bridge's WebSocket on a thread of its own (web_bridge.cpp; docs/design/browser.md section 8.1).
#pragma once

#include <string>

namespace html_web {

// Called on the main thread with NetworkThread::Bridge::Open (2) when the bridge's WebSocket opens, Closed (3) when it closes
// or fails.
// Set before emscripten_init_websocket_to_posix_socket_bridge.
void setBridgeStateCallback(void (*onState)(int));
// Counters of the bridge thread, as a JSON object (cpp_html_state's "bridgeThread").
std::string bridgeThreadState();

}  // namespace html_web
