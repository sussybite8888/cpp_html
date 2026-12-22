# Routes owned by webapi-websocket-eventsource (src/webapi/test/eventsource_test.cpp), served by tools/http_test_server.py.
# Server-sent events under /es/ (text/event-stream, chunked):
#   /es/page.html          an empty page: the document the tests run in
#   /es/basic              a comment, "one", a typed event with an id, a two-line event, then the stream ends
#   /es/reconnect?k=KEY    hit 1: retry 40 + id a1 + "first", ends; later hits: "lastid=<Last-Event-ID header>", ends
#   /es/seq?n=N&size=S     events 0..N-1 (id = index, S bytes of data) from Last-Event-ID + 1, then holds the stream open
#   /es/headers            one event whose data is the request headers as JSON, then holds the stream open
#   /es/hold               one event, then holds the stream open
#   /es/status?code=C      status C with Content-Type text/event-stream;  /es/wrong-type: 200 text/plain;  /es/no-content: 204
#   /es/cors-ok            like /es/hold with Access-Control-Allow-Origin: *
#   /es/cors-reconnect?k=KEY  like /es/reconnect with Access-Control-Allow-Origin: *; OPTIONS (a preflight) gets 405
#   /es/event-names        events typed "caf\u00e9" and "a\0b", then a plain one; then holds the stream open
#   /es/redirect           302 to /es/hold
import json, time

HITS = {}


def stream(h, chunks, hold=0.0, extra=()):
    h.send_response(200)
    for k, v in [("Content-Type", "text/event-stream"), ("Cache-Control", "no-cache"), ("Transfer-Encoding", "chunked")] + list(extra):
        h.send_header(k, v)
    h.end_headers()
    for c in chunks:
        h.wfile.write(b"%x\r\n%s\r\n" % (len(c), c))
        h.wfile.flush()
    if hold:
        time.sleep(hold)
    h.wfile.write(b"0\r\n\r\n")
    h.wfile.flush()
    h.close_connection = True


def basic(h):
    stream(h, [b": a comment\n\n", b"data: one\n\n", b"event: custom\nid: 7\ndata: two\n\n", b"data: a\ndata: b\n\n"])


def reconnect(h):
    key = h.q("k", "x")
    HITS[key] = HITS.get(key, 0) + 1
    if HITS[key] == 1:
        stream(h, [b"retry: 40\nid: a1\ndata: first\n\n"])
    else:
        stream(h, [("data: lastid=%s\n\n" % h.headers.get("Last-Event-ID", "")).encode()], hold=0.3)


def cors_reconnect(h):
    allow = [("Access-Control-Allow-Origin", "*")]
    if h.command == "OPTIONS":  # EventSource requests are never preflighted (HTML 9.2.2; no unsafe-request flag)
        return h.respond(405, allow, "")
    key = h.q("k", "x")
    HITS[key] = HITS.get(key, 0) + 1
    if HITS[key] == 1:
        stream(h, [b"retry: 40\nid: a1\ndata: first\n\n"], extra=allow)
    else:
        stream(h, [("data: lastid=%s\n\n" % h.headers.get("Last-Event-ID", "")).encode()], hold=0.3, extra=allow)


def seq(h):
    n, size = int(h.q("n", "200")), int(h.q("size", "1000"))
    start = int(h.headers.get("Last-Event-ID", "-1")) + 1
    stream(h, [("id: %d\ndata: %d:%s\n\n" % (i, i, "x" * size)).encode() for i in range(start, n)], hold=1.0)


def status(h):
    h.respond(int(h.q("code", "200")), [("Content-Type", "text/event-stream")], "data: no\n\n")


ROUTES = {
    "/es/page.html": lambda h: h.respond(200, [("Content-Type", "text/html")], "<!doctype html><title>es</title>"),
    "/es/basic": basic, "/es/reconnect": reconnect, "/es/seq": seq, "/es/status": status,
    "/es/headers": lambda h: stream(h, [("data: %s\n\n" % json.dumps({k.lower(): v for k, v in h.headers.items()})).encode()], hold=1.0),
    "/es/hold": lambda h: stream(h, [b"data: held\n\n"], hold=1.0),
    "/es/wrong-type": lambda h: h.respond(200, [("Content-Type", "text/plain")], "data: no\n\n"),
    "/es/no-content": lambda h: h.respond(204, [("Content-Type", "text/event-stream")], ""),
    "/es/cors-ok": lambda h: stream(h, [b"data: cors\n\n"], hold=1.0, extra=[("Access-Control-Allow-Origin", "*")]),
    "/es/cors-reconnect": cors_reconnect,
    "/es/event-names": lambda h: stream(h, ["event: caf\u00e9\ndata: 1\n\nevent: a\0b\ndata: 2\n\ndata: end\n\n".encode()], hold=1.0),
    "/es/redirect": lambda h: h.respond(302, [("Location", "/es/hold")], ""),
}
