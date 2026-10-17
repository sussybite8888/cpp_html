# Routes owned by loader-http, served by tools/http_test_server.py (every tests/http_routes/*.py is loaded).
ROUTES = {
    "/loader-http/ping": lambda h: h.respond(200, [("Content-Type", "text/plain")], "pong from tests/http_routes"),
}
