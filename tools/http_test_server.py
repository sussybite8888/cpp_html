#!/usr/bin/env python3
"""HTTP/1.1 test server for the loader and fetch/XHR tests (stdlib only).

  http_test_server.py [--port N] [--host H] [--routes DIR]

Prints "PORT <n>" on stdout once it listens (N=0 picks a free port) and exits when stdin reaches EOF, so a test
that starts it with a pipe never leaves it behind. Every tests/http_routes/*.py (or DIR/*.py) module exporting
ROUTES = {path: handler} is loaded at start-up; handler(h) receives the request object `h` (see Req below) and
answers with h.respond / h.respond_chunked. Built-in routes cover redirects, content codings, cookies, CORS,
caching and slow responses; modules may override them.
"""
import argparse, glob, gzip, importlib.util, json, os, struct, sys, threading, time, zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlsplit

sys.dont_write_bytecode = True  # route modules live in the source tree; leave no __pycache__ behind

STATE = {"lock": threading.Lock(), "counters": {}}


def bump(name):
    with STATE["lock"]:
        STATE["counters"][name] = STATE["counters"].get(name, 0) + 1
        return STATE["counters"][name]


def brotli_stored(data):
    """A valid brotli stream made of uncompressed meta-blocks (RFC 7932 section 9.2)."""
    out, first = bytearray(), True
    for i in range(0, len(data), 65536) if data else []:
        chunk = data[i:i + 65536]
        v = ((len(chunk) - 1) << 4 | 1 << 20) if first else ((len(chunk) - 1) << 3 | 1 << 19)
        out += v.to_bytes(3, "little") + chunk
        first = False
    out += b"\x06" if first else b"\x03"
    return bytes(out)


class Req(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "cpp-html-test"

    def log_message(self, *a):
        pass

    def handle_one_request(self):
        try:
            super().handle_one_request()
        except (BrokenPipeError, ConnectionResetError):
            self.close_connection = True

    def _dispatch(self):
        parts = urlsplit(self.path)
        self.route, self.query = parts.path, parse_qs(parts.query, keep_blank_values=True)
        n = int(self.headers.get("Content-Length") or 0)
        self.body = self.rfile.read(n) if n else b""
        handler = self.server.routes.get(self.route)
        if handler is None:
            return self.respond(404, [("Content-Type", "text/plain")], b"not found: " + self.route.encode())
        handler(self)

    do_GET = do_POST = do_PUT = do_DELETE = do_PATCH = do_HEAD = do_OPTIONS = _dispatch

    def q(self, name, default=""):
        return self.query.get(name, [default])[0]

    def respond(self, status=200, headers=(), body=b"", reason=None):
        if isinstance(body, str):
            body = body.encode()
        self.send_response(status, reason)
        names = {k.lower() for k, _ in headers}
        for k, v in headers:
            self.send_header(k, v)
        if "content-length" not in names and status not in (204, 304) and status >= 200:
            self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if self.command != "HEAD" and status not in (204, 304):
            self.wfile.write(body)
            self.wfile.flush()

    def respond_chunked(self, status, headers, chunks, delay=0.0):
        self.send_response(status)
        for k, v in headers:
            self.send_header(k, v)
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        for c in chunks:
            if delay:
                time.sleep(delay)
            self.wfile.write(b"%x\r\n%s\r\n" % (len(c), c))
            self.wfile.flush()
        self.wfile.write(b"0\r\n\r\n")


def echo(h):
    d = {"method": h.command, "path": h.path, "body": h.body.decode("latin-1"),
         "headers": {k.lower(): v for k, v in h.headers.items()}}
    h.respond(200, [("Content-Type", "application/json")], json.dumps(d))


def redirect(h):
    hs = [("Location", h.q("to", "/hello"))] + [("Set-Cookie", c) for c in h.query.get("cookie", [])]
    if h.q("acao"):
        hs.append(("Access-Control-Allow-Origin", h.headers.get("Origin", "")))
    h.respond(int(h.q("code", "302")), hs, "moved")


def redirect_chain(h):
    n = int(h.q("n", "3"))
    h.respond(302, [("Location", "/redirect-chain?n=%d" % (n - 1) if n > 1 else "/hello")], "")


def coding(kind):
    text = (b"The quick brown fox jumps over the lazy dog. " * 200)

    def handler(h):
        body = {"gzip": lambda: gzip.compress(text), "deflate": lambda: zlib.compress(text), "raw-deflate": lambda: zlib.compress(text)[2:-4],
                "br": lambda: brotli_stored(text), "gzip-br": lambda: brotli_stored(gzip.compress(text)),
                "bad-gzip": lambda: b"\x1f\x8b\x08\x00" + b"\xff" * 40, "unknown": lambda: text}[kind]()
        enc = {"gzip": "gzip", "deflate": "deflate", "raw-deflate": "deflate", "br": "br", "gzip-br": "gzip, br", "bad-gzip": "gzip", "unknown": "zstd-x"}[kind]
        if h.q("chunked"):
            return h.respond_chunked(200, [("Content-Type", "text/plain; charset=utf-8"), ("Content-Encoding", enc)],
                                     [body[i:i + 97] for i in range(0, len(body), 97)])
        h.respond(200, [("Content-Type", "text/plain; charset=utf-8"), ("Content-Encoding", enc)], body)
    return handler


def set_cookie(h):
    h.respond(200, [("Content-Type", "text/plain")] + [("Set-Cookie", v) for v in h.query.get("h", [])], "ok")


def cookies(h):
    h.respond(200, [("Content-Type", "text/plain")], h.headers.get("Cookie", ""))


def cors(h):
    """Query: acao, acac, methods, headers, maxage, expose, status (preflight status), body."""
    origin = h.headers.get("Origin", "")
    hs = [("Content-Type", "text/plain")]
    acao = h.q("acao", origin)
    if acao:
        hs.append(("Access-Control-Allow-Origin", "*" if acao == "*" else acao))
    if h.q("acac"):
        hs.append(("Access-Control-Allow-Credentials", h.q("acac")))
    if h.command == "OPTIONS":
        bump("preflight")
        for k, name in (("methods", "Access-Control-Allow-Methods"), ("headers", "Access-Control-Allow-Headers"), ("maxage", "Access-Control-Max-Age")):
            if h.q(k):
                hs.append((name, h.q(k)))
        STATE["last_preflight"] = {k.lower(): v for k, v in h.headers.items()}
        return h.respond(int(h.q("status", "204")), hs, "")
    bump("cors-main")
    if h.q("expose"):
        hs.append(("Access-Control-Expose-Headers", h.q("expose")))
    hs.append(("X-Secret", "1"))
    h.respond(200, hs, h.q("body", "cors-body"))


def counter(h):
    name = h.q("name")
    if h.q("reset"):
        with STATE["lock"]:
            STATE["counters"].clear()
            return h.respond(200, [], "0")
    h.respond(200, [("Content-Type", "text/plain")], str(STATE["counters"].get(name, 0)) + (
        "\n" + json.dumps(STATE.get("last_preflight", {})) if name == "preflight" else ""))


def cacheable(h):
    """/cacheable?id=X&cc=max-age=60&etag=1&lm=1&vary=Accept-Language: body "X:<n>" where n counts origin hits."""
    key = h.q("id", "x")
    etag, lm = '"v1-%s"' % key, "Wed, 21 Oct 2015 07:28:00 GMT"
    hs = [("Content-Type", "text/plain")]
    if h.q("cc"):
        hs.append(("Cache-Control", h.q("cc")))
    if h.q("etag"):
        hs.append(("ETag", etag))
    if h.q("lm"):
        hs.append(("Last-Modified", lm))
    if h.q("vary"):
        hs.append(("Vary", h.q("vary")))
    hs.append(("Date", time.strftime("%a, %d %b %Y %H:%M:%S GMT", time.gmtime())))
    if (h.q("etag") and h.headers.get("If-None-Match") == etag) or (h.q("lm") and h.headers.get("If-Modified-Since") == lm):
        bump("304:" + key)
        return h.respond(304, hs, "")
    n = bump("hit:" + key)
    h.respond(200, hs, "%s:%d:%s" % (key, n, h.headers.get("Accept-Language", "")))


def slow(h):
    time.sleep(int(h.q("ms", "200")) / 1000)
    h.respond(200, [("Content-Type", "text/plain")], "slow")


def slow_body(h):
    h.respond_chunked(200, [("Content-Type", "text/plain")], [b"one ", b"two ", b"three"], int(h.q("ms", "50")) / 1000)


def truncated(h):  # Content-Length larger than what is sent, then close
    h.send_response(200)
    h.send_header("Content-Length", "1000")
    h.end_headers()
    h.wfile.write(b"short")
    h.wfile.flush()
    h.close_connection = True


ROUTES = {
    "/hello": lambda h: h.respond(200, [("Content-Type", "text/plain; charset=utf-8")], "hello"),
    "/echo": echo, "/redirect": redirect, "/redirect-chain": redirect_chain,
    "/redirect-loop": lambda h: h.respond(302, [("Location", "/redirect-loop")], ""),
    "/status": lambda h: h.respond(int(h.q("code", "200")), [("Content-Type", "text/plain")], "status " + h.q("code", "200")),
    "/gzip": coding("gzip"), "/deflate": coding("deflate"), "/raw-deflate": coding("raw-deflate"), "/br": coding("br"),
    "/gzip-br": coding("gzip-br"), "/bad-gzip": coding("bad-gzip"), "/unknown-coding": coding("unknown"),
    "/chunked": lambda h: h.respond_chunked(200, [("Content-Type", "text/plain")], [b"abc", b"def", b"ghi"]),
    "/set-cookie": set_cookie, "/cookies": cookies, "/cors": cors, "/counter": counter, "/cacheable": cacheable,
    "/slow": slow, "/slow-body": slow_body, "/truncated": truncated,
    "/no-type": lambda h: h.respond(200, [], b"\x89PNG\r\n\x1a\n" + b"\0" * 16),
    "/nosniff": lambda h: h.respond(200, [("Content-Type", "text/plain"), ("X-Content-Type-Options", "nosniff")], "<html>"),
    "/empty-204": lambda h: h.respond(204, [], ""),
    "/refresh-policy": lambda h: h.respond(302, [("Location", "/echo"), ("Referrer-Policy", "no-referrer")], ""),
}


def load_routes(dirs):
    routes = dict(ROUTES)
    for d in dirs:
        for path in sorted(glob.glob(os.path.join(d, "*.py"))):
            spec = importlib.util.spec_from_file_location("http_routes_" + os.path.basename(path)[:-3], path)
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            routes.update(getattr(mod, "ROUTES", {}))
    return routes


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--routes", action="append", default=None)
    a = ap.parse_args()
    dirs = a.routes or [os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "http_routes")]
    server = ThreadingHTTPServer((a.host, a.port), Req)
    server.daemon_threads = True
    server.routes = load_routes(dirs)
    print("PORT %d" % server.server_address[1], flush=True)
    threading.Thread(target=lambda: (sys.stdin.read(), os._exit(0)), daemon=True).start()
    server.serve_forever()


if __name__ == "__main__":
    main()
