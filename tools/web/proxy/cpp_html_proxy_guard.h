// cpp_html's additions to Emscripten's websocket_to_posix_proxy (tools/web/build_proxy.py copies the stock sources, adds
// this file and patches calls to it in). The stock proxy listens on every interface and relays for any WebSocket client,
// which would let every web page open in the user's browser use it as a TCP relay into the LAN; it also passes the
// client's (musl, wasm32) socket addresses, flags and error numbers to the host unchanged, which is wrong on macOS.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>

#ifdef __cplusplus
extern "C" {
#endif

// Reads the session token (environment variable CPP_HTML_PROXY_TOKEN, at least 16 of [A-Za-z0-9_-]; never argv, which
// other users can see) and the allowed page origins (--origin <origin>, one or more) after argv[1], the port. Exits on error.
void cpp_html_guard_init(int argc, char** argv);
// Reads the whole WebSocket upgrade request (at most `cap` - 1 bytes, 5 s) into `buf`. A request that is not a GET of
// "/?token=<token>" with an allowed Origin header and a WebSocket upgrade is answered 403 and refused. Returns the
// request's length, or -1 when the connection is to be closed.
int cpp_html_guard_handshake(int fd, char* buf, size_t cap);
// Least privilege: the client may make outgoing TCP connections only (socket, connect, send, recv, shutdown, the socket
// options, getsockname, getpeername, getaddrinfo). False for every other call (bind, listen, accept, UDP...).
int cpp_html_guard_call_allowed(int function);
int cpp_html_guard_socket_allowed(int hostDomain, int hostType);

// The client's ABI (musl on wasm32: a 16-bit family first, Linux numbering) and this host's.
int cpp_html_sockaddr_from_client(const uint8_t* in, uint32_t inLen, struct sockaddr_storage* out, socklen_t* outLen);
void cpp_html_sockaddr_to_client(const void* hostAddr, uint32_t len, uint8_t* out);  // in place is fine
int cpp_html_family_from_client(int family);
int cpp_html_family_to_client(int family);
int cpp_html_ai_flags_from_client(int flags);
int cpp_html_msg_flags_from_client(int flags);
int cpp_html_errno_to_client(int hostErrno);
int cpp_html_gai_to_client(int hostEai);
// connect() that gives up after `timeoutMs` (the native network thread's 30 s connect timeout).
int cpp_html_connect(int fd, const struct sockaddr* addr, socklen_t len, int timeoutMs);

#ifdef __cplusplus
}
#endif
