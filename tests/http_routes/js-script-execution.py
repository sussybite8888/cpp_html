# Routes owned by js-script-execution (module graph tests in src/js/test/script_test.cpp), served by
# tools/http_test_server.py.
#   /jse/m?src=<module source>&ct=<Content-Type>&acao=<Access-Control-Allow-Origin>&status=<code>
# answers the source as the body; ct defaults to text/javascript, no ACAO header unless asked.
# /jse/count?name=<x> counts requests to /jse/m with that src (fetch deduplication checks).
COUNTS = {}


def module(h):
    src = h.q("src")
    COUNTS[src] = COUNTS.get(src, 0) + 1
    headers = [("Content-Type", h.q("ct", "text/javascript"))]
    if h.q("acao"):
        headers.append(("Access-Control-Allow-Origin", h.q("acao")))
    h.respond(int(h.q("status", "200")), headers, src)


def count(h):
    h.respond(200, [("Content-Type", "text/plain"), ("Access-Control-Allow-Origin", "*")], str(COUNTS.get(h.q("src"), 0)))


ROUTES = {"/jse/m": module, "/jse/count": count}
