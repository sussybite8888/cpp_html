#!/usr/bin/env python3
"""Builds html_web's socket proxy: a patched copy of Emscripten's websocket_to_posix_proxy (docs/design/browser.md §8).

    python3 tools/web/build_proxy.py <build-dir> [--emscripten-root DIR]

The stock sources (<emscripten>/tools/websocket_to_posix_proxy/src, never edited) are copied to
<build-dir>/web-proxy/src together with tools/web/proxy/cpp_html_proxy_guard.{h,c}, patched, and compiled with the host's
C and C++ compilers into <build-dir>/web-proxy/websocket_to_posix_proxy. The patches:

  * listen on 127.0.0.1 only (the stock proxy listens on every interface);
  * accept a WebSocket only with the session token (?token=, from CPP_HTML_PROXY_TOKEN) and an allowed Origin (--origin),
    reading the whole upgrade request; anything else gets 403;
  * allow outgoing TCP only: socket (TCP over IPv4/IPv6), connect, send, recv, shutdown, socket options, getsockname,
    getpeername and getaddrinfo; every other call is refused with EACCES;
  * translate the client's (musl, wasm32) socket addresses, address families, getaddrinfo flags, send/recv flags and
    error numbers to and from the host's (they differ on macOS);
  * connect gives up after 30 s; shutdown(SHUT_RDWR) always closes; a recv asks for at most 1 MB.

Each patch must match the stock source exactly once, so a changed Emscripten fails loudly here instead of building an
unguarded proxy. Rebuilds only when an input changed. Exit status 0 on success.
"""

import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GUARD_FILES = ("cpp_html_proxy_guard.h", "cpp_html_proxy_guard.c")


def emscripten_root(explicit=None):
    if explicit:
        return explicit
    try:
        out = subprocess.run(["em-config", "EMSCRIPTEN_ROOT"], capture_output=True, text=True, check=True).stdout.strip()
        if out:
            return out
    except (OSError, subprocess.CalledProcessError):
        pass
    emcc = shutil.which("emcc")
    if emcc:
        real = os.path.realpath(emcc)
        for candidate in (os.path.dirname(real), os.path.join(os.path.dirname(os.path.dirname(real)), "libexec")):
            if os.path.isdir(os.path.join(candidate, "tools", "websocket_to_posix_proxy")):
                return candidate
    sys.exit("build_proxy: cannot find Emscripten (em-config EMSCRIPTEN_ROOT); pass --emscripten-root")


def replace_once(text, old, new, what):
    count = text.count(old)
    if count != 1:
        sys.exit(f"build_proxy: patch '{what}' matched {count} times; Emscripten's proxy source changed, update tools/web/build_proxy.py")
    return text.replace(old, new)


def patch_main(src):
    src = replace_once(src, '#include "socket_registry.h"\n',
                       '#include "socket_registry.h"\n#include "cpp_html_proxy_guard.h"\n', "main include")
    src = replace_once(src, """  // Waiting for connection upgrade handshake
  char buf[BUFFER_SIZE];
  int read = recv(client_fd, buf, BUFFER_SIZE, 0);

  if (!read) {
    CloseWebSocket(client_fd);
    EXIT_THREAD(0);
  }

  if (read < 0) {
    fprintf(stderr, "Client read failed\\n");
    CloseWebSocket(client_fd);
    EXIT_THREAD(0);
  }
""", """  // cpp_html: the whole upgrade request, with the session token and an allowed Origin, or 403 and closed.
  char buf[BUFFER_SIZE];
  char request[16384];
  if (cpp_html_guard_handshake(client_fd, request, sizeof(request)) < 0) {
    CloseWebSocket(client_fd);
    EXIT_THREAD(0);
  }
""", "handshake read")
    src = replace_once(src, "  SendHandshake(client_fd, buf);\n", "  SendHandshake(client_fd, request);\n", "handshake reply")
    src = replace_once(src, "  const int port = atoi(argv[1]);\n",
                       "  const int port = atoi(argv[1]);\n  cpp_html_guard_init(argc, argv);\n", "guard init")
    src = replace_once(src, "  server.sin_addr.s_addr = htonl(INADDR_ANY);\n",
                       "  server.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // cpp_html: this machine only\n", "loopback bind")
    src = replace_once(src, 'is now listening for WebSocket connections to ws://localhost:%d/',
                       'is now listening for WebSocket connections to ws://127.0.0.1:%d/ (cpp_html: token and origin required)',
                       "banner")
    return src


def patch_proxy(src):
    src = replace_once(src, '#include "socket_registry.h"\n',
                       '#include "socket_registry.h"\n#include "cpp_html_proxy_guard.h"\n', "proxy include")
    # Error numbers go back in the client's numbering.
    src, n = re.subn(r"(r(?:\.|->)errno_ = )([^;]+);", r"\1cpp_html_errno_to_client(\2);", src)
    if n < 10:
        sys.exit(f"build_proxy: errno patch matched {n} times")
    # socket(): TCP over IPv4 or IPv6 only.
    src = replace_once(src, "  SOCKET_T ret = socket(d->domain, d->type, d->protocol);\n",
                       "  SOCKET_T ret = cpp_html_guard_socket_allowed(d->domain, d->type) ? socket(d->domain, d->type, d->protocol)\n"
                       "                                                                   : (errno = EACCES, -1);\n", "socket")
    # connect(): the client's address in the host's layout, and a timeout.
    src = replace_once(src, "    ret = connect(d->socket, (struct sockaddr*)d->address, actualAddressLen);\n", """    {
      struct sockaddr_storage hostAddress;
      socklen_t hostLength = 0;
      ret = cpp_html_sockaddr_from_client(d->address, (uint32_t)actualAddressLen, &hostAddress, &hostLength) == 0
                ? cpp_html_connect(d->socket, (struct sockaddr*)&hostAddress, hostLength, 30000)
                : (errno = EAFNOSUPPORT, -1);
    }
""", "connect")
    # Addresses going back (getsockname, getpeername; accept and recvfrom are refused anyway).
    src, n = re.subn(r"  memcpy\(r->address, address, actualAddressLen\);\n",
                     "  cpp_html_sockaddr_to_client(address, (uint32_t)actualAddressLen, r->address);\n", src)
    if n != 3:
        sys.exit(f"build_proxy: address patch matched {n} times")
    # send/recv flags.
    src = replace_once(src, "    ret = send(d->socket, (const char *)d->message, actualBytes, d->flags);\n",
                       "    ret = send(d->socket, (const char *)d->message, actualBytes, cpp_html_msg_flags_from_client(d->flags));\n", "send")
    src = replace_once(src, "    ret = recv(d->socket, (char *)buffer, d->length, d->flags);\n",
                       "    ret = recv(d->socket, (char *)buffer, d->length, cpp_html_msg_flags_from_client(d->flags));\n", "recv")
    src, n = re.subn(r"  uint8_t \*buffer = \(uint8_t ?\*\)malloc\(d->length\);\n",
                     "  if (d->length > (1u << 20)) d->length = 1u << 20;  // cpp_html: at most 1 MB per recv\n"
                     "  uint8_t *buffer = (uint8_t*)malloc(d->length);\n", src)
    if n != 2:
        sys.exit(f"build_proxy: recv size patch matched {n} times")
    # shutdown(SHUT_RDWR) is the client's close(): the socket goes even when the peer already reset the connection.
    src = replace_once(src, "    if (errorCode == 0 && d->how == SHUTDOWN_BIDIRECTIONAL) {\n",
                       "    if (d->how == SHUTDOWN_BIDIRECTIONAL) {\n", "shutdown closes")
    # getaddrinfo: hints in the host's numbering, results in the client's.
    start = src.index("void Getaddrinfo(")
    end = src.index("void Getnameinfo(", start)
    body = src[start:end]
    body = replace_once(body, "  hints.ai_flags = d->ai_flags;\n  hints.ai_family = d->ai_family;\n",
                        "  hints.ai_flags = cpp_html_ai_flags_from_client(d->ai_flags);\n"
                        "  hints.ai_family = cpp_html_family_from_client(d->ai_family);\n", "getaddrinfo hints")
    body = replace_once(body, "  r->ret = ret;\n", "  r->ret = cpp_html_gai_to_client(ret);\n", "getaddrinfo result")
    body = replace_once(body, "    o->ai_family = ai->ai_family;\n", "    o->ai_family = cpp_html_family_to_client(ai->ai_family);\n",
                        "getaddrinfo family")
    body = replace_once(body, "    memcpy(o->ai_addr, ai->ai_addr, ai->ai_addrlen);\n",
                        "    cpp_html_sockaddr_to_client(ai->ai_addr, (uint32_t)ai->ai_addrlen, o->ai_addr);\n", "getaddrinfo address")
    src = src[:start] + body + src[end:]
    # Every call but the allowed ones is answered with EACCES (a result large enough for any of them, so the client's
    # waiting thread wakes up instead of hanging on a result it considers short).
    src = replace_once(src, "void ProcessWebSocketMessage(int client_fd, uint8_t *payload, uint64_t numBytes) {\n", """static void RefuseCall(int client_fd, int callId) {
  uint8_t result[4096];
  memset(result, 0, sizeof(result));
  int fields[3] = {callId, -1, 13 /* EACCES */};
  memcpy(result, fields, sizeof(fields));
  SendWebSocketMessage(client_fd, result, sizeof(result));
}

void ProcessWebSocketMessage(int client_fd, uint8_t *payload, uint64_t numBytes) {
""", "refuse helper")
    src = replace_once(src, """  SocketCallHeader *header = (SocketCallHeader*)payload;
  if (header->function == POSIX_SOCKET_MSG_RECV ||""", """  SocketCallHeader *header = (SocketCallHeader*)payload;
  if (!cpp_html_guard_call_allowed(header->function)) {
    fprintf(stderr, "websocket_to_posix_proxy (cpp_html): refused socket call %d\\n", header->function);
    RefuseCall(client_fd, header->callId);
    return;
  }
  if (header->function == POSIX_SOCKET_MSG_RECV ||""", "call filter")
    return src


def inputs_digest(stock_dir, root):
    h = hashlib.sha256()
    for name in sorted(os.listdir(stock_dir)):
        with open(os.path.join(stock_dir, name), "rb") as f:
            h.update(name.encode() + b"\0" + f.read())
    for path in [os.path.abspath(__file__)] + [os.path.join(HERE, "proxy", n) for n in GUARD_FILES]:
        with open(path, "rb") as f:
            h.update(f.read())
    h.update(root.encode())
    return h.hexdigest()


def build(build_dir, emscripten=None, quiet=False):
    """Builds (or finds up to date) the patched proxy; returns its path."""
    root = emscripten_root(emscripten)
    stock = os.path.join(root, "tools", "websocket_to_posix_proxy", "src")
    if not os.path.isdir(stock):
        sys.exit(f"build_proxy: no proxy sources at {stock}")
    out_dir = os.path.join(os.path.abspath(build_dir), "web-proxy")
    binary = os.path.join(out_dir, "websocket_to_posix_proxy")
    stamp = os.path.join(out_dir, "inputs.sha256")
    digest = inputs_digest(stock, root)
    if os.path.exists(binary) and os.path.exists(stamp) and open(stamp).read().strip() == digest:
        return binary
    src_dir = os.path.join(out_dir, "src")
    shutil.rmtree(src_dir, ignore_errors=True)
    os.makedirs(src_dir)
    for name in os.listdir(stock):
        shutil.copyfile(os.path.join(stock, name), os.path.join(src_dir, name))
    for name in GUARD_FILES:
        shutil.copyfile(os.path.join(HERE, "proxy", name), os.path.join(src_dir, name))
    for name, patch in (("main.cpp", patch_main), ("websocket_to_posix_proxy.c", patch_proxy)):
        path = os.path.join(src_dir, name)
        with open(path, encoding="utf-8") as f:
            text = f.read()
        with open(path, "w", encoding="utf-8") as f:
            f.write(patch(text))
    objects = []
    for name in sorted(os.listdir(src_dir)):
        source = os.path.join(src_dir, name)
        if name.endswith(".c"):
            cmd = [os.environ.get("CC", "cc"), "-O2", "-Wall", "-c", source]
        elif name.endswith(".cpp"):
            cmd = [os.environ.get("CXX", "c++"), "-O2", "-Wall", "-std=c++17", "-c", source]
        else:
            continue
        obj = os.path.join(out_dir, name + ".o")
        subprocess.run(cmd + ["-o", obj], check=True)
        objects.append(obj)
    subprocess.run([os.environ.get("CXX", "c++"), *objects, "-o", binary, "-lpthread"], check=True)
    for obj in objects:
        os.remove(obj)
    with open(stamp, "w") as f:
        f.write(digest + "\n")
    if not quiet:
        print(f"build_proxy: built {binary}")
    return binary


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("build_dir")
    ap.add_argument("--emscripten-root")
    args = ap.parse_args()
    print(build(args.build_dir, args.emscripten_root))


if __name__ == "__main__":
    main()
