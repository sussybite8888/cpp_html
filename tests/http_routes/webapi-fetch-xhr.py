# Routes owned by webapi-fetch-xhr (tests/bindings/fetch/*.js, src/webapi/test/{fetch,xhr}_test.cpp), served by
# tools/http_test_server.py. The built-in /echo, /redirect, /cors, /cookies, /set-cookie, /slow and /chunked routes are
# used as well; everything here lives under /fx/.
#   /fx/page.html            an empty page: the document the JS tests run in (so same-origin is the server's origin)
#   /fx/headers?...          200 with the response headers given as h=Name:Value (repeatable), body "ok"
#   /fx/type?ct=<type>&body=<text>|hex=<bytes>   body (UTF-8 text or raw hex bytes) with the given Content-Type
#   /fx/bytes?n=<count>      count bytes 0,1,2,... (wrapping at 256), application/octet-stream
#   /fx/upload               JSON {method, length, type, sha} of the request body
#   /fx/auth                 401 with WWW-Authenticate unless Authorization is Basic user:pass; echoes the user
#   /fx/cookie-echo          the Cookie request header as text/plain
#   /fx/redirect-cors?to=&acao=   302 with Location and Access-Control-Allow-Origin
#   /fx/json, /fx/xml, /fx/html   fixed documents of those types
#   /fx/status?code=&text=   a response with that status line and no body for 1xx/204/304
#   /fx/multi-cookie         two Set-Cookie headers
#   /fx/hits?name=upload     how many requests /fx/upload has served (beacon tests)
#   /fx/preflight-log        the Access-Control-Request-* headers of the last OPTIONS on /fx/cors-put, as JSON
#   /fx/cors-put             allows PUT with custom headers cross-origin (any origin, credentials optional)
import hashlib, json

LAST_OPTIONS = {}
HITS = {}


def bump_hits(name):
    HITS[name] = HITS.get(name, 0) + 1


def headers_route(h):
    hs = [("Content-Type", "text/plain")]
    for item in h.query.get("h", []):
        name, _, value = item.partition(":")
        hs.append((name, value))
    h.respond(200, hs, "ok")


def typed(h):
    body = bytes.fromhex(h.q("hex")) if h.q("hex") else h.q("body", "").encode()
    h.respond(200, [("Content-Type", h.q("ct", "text/plain"))], body)


def binary(h):
    n = int(h.q("n", "256"))
    h.respond(200, [("Content-Type", "application/octet-stream")], bytes(i % 256 for i in range(n)))


def upload(h):
    bump_hits("upload")
    d = {"method": h.command, "length": len(h.body), "type": h.headers.get("Content-Type", ""),
         "sha": hashlib.sha1(h.body).hexdigest(), "body": h.body.decode("latin-1")}
    h.respond(200, [("Content-Type", "application/json")], json.dumps(d))


def auth(h):
    import base64
    value = h.headers.get("Authorization", "")
    if value.startswith("Basic "):
        user = base64.b64decode(value[6:]).decode("latin-1")
        return h.respond(200, [("Content-Type", "text/plain")], user)
    h.respond(401, [("WWW-Authenticate", 'Basic realm="fx"'), ("Content-Type", "text/plain")], "denied")


def redirect_cors(h):
    hs = [("Location", h.q("to", "/hello"))]
    if h.q("acao"):
        hs.append(("Access-Control-Allow-Origin", h.q("acao")))
    h.respond(int(h.q("code", "302")), hs, "moved")


def status(h):
    code = int(h.q("code", "200"))
    h.respond(code, [("Content-Type", "text/plain")], h.q("body", "s%d" % code), reason=h.q("text") or None)


def multi_cookie(h):
    h.respond(200, [("Content-Type", "text/plain"), ("Set-Cookie", "fxa=1; Path=/"), ("Set-Cookie", "fxb=2; Path=/")], "ok")


def cors_put(h):
    origin = h.headers.get("Origin", "")
    hs = [("Content-Type", "text/plain"), ("Access-Control-Allow-Origin", origin or "*"),
          ("Access-Control-Allow-Credentials", "true"), ("Access-Control-Expose-Headers", "x-visible")]
    if h.command == "OPTIONS":
        LAST_OPTIONS.clear()
        LAST_OPTIONS.update({k.lower(): v for k, v in h.headers.items() if k.lower().startswith("access-control-request")})
        hs += [("Access-Control-Allow-Methods", "PUT, DELETE"), ("Access-Control-Allow-Headers", "x-custom, content-type"),
               ("Access-Control-Max-Age", "0")]
        return h.respond(204, hs, "")
    hs += [("X-Visible", "seen"), ("X-Hidden", "unseen")]
    h.respond(200, hs, h.command + ":" + h.body.decode("latin-1"))


ROUTES = {
    "/fx/page.html": lambda h: h.respond(200, [("Content-Type", "text/html")], "<!doctype html><title>fx</title><body></body>"),
    "/fx/headers": headers_route, "/fx/type": typed, "/fx/bytes": binary, "/fx/upload": upload, "/fx/auth": auth,
    "/fx/cookie-echo": lambda h: h.respond(200, [("Content-Type", "text/plain")], h.headers.get("Cookie", "")),
    "/fx/redirect-cors": redirect_cors, "/fx/status": status, "/fx/multi-cookie": multi_cookie,
    "/fx/json": lambda h: h.respond(200, [("Content-Type", "application/json")], '{"a":1,"b":[true,null,"x"]}'),
    "/fx/xml": lambda h: h.respond(200, [("Content-Type", "application/xml")], '<?xml version="1.0"?><root><item id="1">one</item><item id="2">two</item></root>'),
    "/fx/html": lambda h: h.respond(200, [("Content-Type", "text/html; charset=utf-8")], "<!doctype html><title>t</title><p id=p>hello</p>"),
    "/fx/cors-put": cors_put,
    "/fx/hits": lambda h: h.respond(200, [("Content-Type", "text/plain")], str(HITS.get(h.q("name"), 0))),
    "/fx/preflight-log": lambda h: h.respond(200, [("Content-Type", "application/json")], json.dumps(LAST_OPTIONS)),
}
