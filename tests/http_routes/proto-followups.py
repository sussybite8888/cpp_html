# Routes owned by proto-followups, served by tools/http_test_server.py: a page whose script, style sheet and image all
# arrive slowly over http, to see the page load through the event loop (an end-to-end check of non-blocking loads).
import time

PAGE = b"""<!DOCTYPE html><html><head><title>pf</title>
<link rel=stylesheet href="/pf/style.css"><script src="/pf/app.js"></script></head>
<body><p id=p>before</p><img id=i src="/pf/pixel.png"></body></html>"""

# A 1x1 PNG.
PNG = bytes.fromhex("89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d49444154789c6360f8cfc00000030101009d5f5a640000000049454e44ae426082")


def slow(handler, body, content_type, ms):
    time.sleep(ms / 1000)
    handler.respond(200, [("Content-Type", content_type)], body)


ROUTES = {
    "/pf/page.html": lambda h: h.respond(200, [("Content-Type", "text/html; charset=utf-8")], PAGE),
    "/pf/style.css": lambda h: slow(h, b"#p { color: rgb(1, 2, 3); margin-left: 7px }", "text/css", 150),
    "/pf/app.js": lambda h: slow(h, b"document.addEventListener('DOMContentLoaded', function() { document.getElementById('p').textContent = 'script ran'; });", "text/javascript", 150),
    "/pf/pixel.png": lambda h: slow(h, PNG, "image/png", 100),
}
