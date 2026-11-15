#!/usr/bin/env python3
"""Serves html_web and starts its socket proxy (docs/design/browser.md §8).

    python3 tools/web/serve.py build-web [--port 8000] [--pages DIR] [--json]

  * A static server on 127.0.0.1 only, for html_web.{html,js,wasm,data} from <build>/apps/html_web, with the headers
    SharedArrayBuffer (pthreads) needs: Cross-Origin-Opener-Policy: same-origin and Cross-Origin-Embedder-Policy:
    require-corp. With --pages DIR it also serves DIR under /pages/ (tools/web/test_web.mjs serves tests/pages).
  * The patched socket proxy (tools/web/build_proxy.py, built into <build>/web-proxy when missing or stale) on a free
    loopback port, with a fresh random token; it accepts WebSockets only from this server's origin and with the token.
  * Prints the URL to open (it carries the proxy's port and the token) and serves until interrupted, then stops the proxy.
    It never opens a browser itself. --json prints one JSON line instead ({url, port, proxyPort, token, pid, proxyPid}).

The page loads sites through the proxy, which makes real TCP connections from this machine, so the URL (and its token) is
for this machine's user only.
"""

import argparse
import http.server
import json
import os
import secrets
import signal
import socket
import subprocess
import sys
import threading
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_proxy  # noqa: E402

TYPES = {
    ".html": "text/html; charset=utf-8", ".htm": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8",
    ".mjs": "text/javascript; charset=utf-8", ".wasm": "application/wasm", ".data": "application/octet-stream",
    ".css": "text/css; charset=utf-8", ".json": "application/json", ".svg": "image/svg+xml", ".png": "image/png",
    ".jpg": "image/jpeg", ".jpeg": "image/jpeg", ".gif": "image/gif", ".webp": "image/webp", ".txt": "text/plain; charset=utf-8",
    ".xml": "application/xml", ".xhtml": "application/xhtml+xml", ".woff": "font/woff", ".woff2": "font/woff2",
    ".ttf": "font/ttf", ".otf": "font/otf", ".ico": "image/x-icon", ".bmp": "image/bmp", ".avif": "image/avif",
}


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def make_handler(app_dir, pages_dir):
    class Handler(http.server.BaseHTTPRequestHandler):
        server_version = "cpp_html-serve"

        def log_message(self, fmt, *args):  # quiet: one line per error only
            pass

        def send_file(self, path, head=False):
            try:
                size = os.path.getsize(path)
            except OSError:
                return self.send_error(404)
            self.send_response(200)
            self.send_header("Content-Type", TYPES.get(os.path.splitext(path)[1].lower(), "application/octet-stream"))
            self.send_header("Content-Length", str(size))
            self.send_header("Cross-Origin-Opener-Policy", "same-origin")
            self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
            self.send_header("Cross-Origin-Resource-Policy", "same-origin")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            if head:
                return
            with open(path, "rb") as f:
                while chunk := f.read(1 << 20):
                    self.wfile.write(chunk)

        def resolve(self):
            path = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path)
            if path == "/":
                return "redirect"
            name = path.lstrip("/")
            if "/" not in name and name.startswith("html_web."):
                return os.path.join(app_dir, name)
            if pages_dir and path.startswith("/pages/"):
                full = os.path.realpath(os.path.join(pages_dir, path[len("/pages/"):]))
                if full == pages_dir or full.startswith(pages_dir + os.sep):
                    return full
            return None

        def do_GET(self, head=False):
            target = self.resolve()
            if target == "redirect":
                self.send_response(302)
                self.send_header("Location", "/html_web.html" + (("?" + self.server.query) if self.server.query else ""))
                self.end_headers()
                return
            if not target or not os.path.isfile(target):
                return self.send_error(404)
            self.send_file(target, head)

        def do_HEAD(self):
            self.do_GET(head=True)

    return Handler


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("build_dir", help="the emscripten build directory (emcmake cmake -B ...)")
    ap.add_argument("--port", type=int, default=8000, help="static server port on 127.0.0.1 (0: any free port)")
    ap.add_argument("--pages", help="also serve this directory under /pages/")
    ap.add_argument("--json", action="store_true", help="print one JSON line with the URL, ports, token and pids")
    args = ap.parse_args()

    build_dir = os.path.abspath(args.build_dir)
    app_dir = os.path.join(build_dir, "apps", "html_web")
    if not os.path.exists(os.path.join(app_dir, "html_web.html")):
        sys.exit(f"serve: no html_web.html in {app_dir}: build it first (ninja -C {args.build_dir} html_web)")
    pages_dir = os.path.realpath(args.pages) if args.pages else None
    proxy_binary = build_proxy.build(build_dir, quiet=True)

    port = args.port or free_port()
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), make_handler(app_dir, pages_dir))
    server.daemon_threads = True
    port = server.server_address[1]
    origins = [f"http://127.0.0.1:{port}", f"http://localhost:{port}"]

    token = secrets.token_urlsafe(24)
    proxy_port = free_port()
    log = open(os.path.join(build_dir, "web-proxy", "proxy.log"), "ab")
    env = dict(os.environ, CPP_HTML_PROXY_TOKEN=token)
    argv = [proxy_binary, str(proxy_port)]
    for origin in origins:
        argv += ["--origin", origin]
    proxy = subprocess.Popen(argv, env=env, stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    for _ in range(100):  # until the proxy listens (a plain TCP connect, refused by its handshake check)
        if proxy.poll() is not None:
            server.server_close()
            sys.exit(f"serve: the proxy exited ({proxy.returncode}); see {build_dir}/web-proxy/proxy.log")
        try:
            socket.create_connection(("127.0.0.1", proxy_port), timeout=0.2).close()
            break
        except OSError:
            threading.Event().wait(0.05)
    server.query = f"proxy={proxy_port}&token={token}"
    url = f"http://127.0.0.1:{port}/html_web.html?{server.query}"

    def stop(*_):
        if proxy.poll() is None:
            proxy.terminate()
            try:
                proxy.wait(5)
            except subprocess.TimeoutExpired:
                proxy.kill()
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    if args.json:
        print(json.dumps({"url": url, "port": port, "proxyPort": proxy_port, "token": token, "pid": os.getpid(),
                          "proxyPid": proxy.pid}), flush=True)
    else:
        print(f"html_web: open {url}\n(the address carries this session's proxy token; Ctrl-C stops the server and the proxy)",
              flush=True)
    try:
        server.serve_forever()
    finally:
        stop()
        server.server_close()
        log.close()


if __name__ == "__main__":
    main()
