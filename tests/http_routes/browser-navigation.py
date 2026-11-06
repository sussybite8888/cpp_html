# Routes owned by browser-navigation, served by tools/http_test_server.py: pages that log their lifecycle to the parent, an
# echo of the request (method, query, body, referrer), every response type a navigation handles, redirects and slow pages.
import time
from urllib.parse import parse_qs, urlsplit

# Reports every lifecycle event of this document to top.log.
LOGGER = b"""<script>
(function() {
  var up = top;
  if (up === window) window.log = [];
  var tag = location.pathname.split('/').pop() + location.search + location.hash;
  function add(s) { if (up.log) up.log.push(tag + ':' + s); }
  add('script rs=' + document.readyState);
  document.addEventListener('readystatechange', function() { add('readystatechange ' + document.readyState); });
  document.addEventListener('DOMContentLoaded', function() { add('DOMContentLoaded'); });
  document.addEventListener('visibilitychange', function() { add('visibilitychange ' + document.visibilityState); });
  window.addEventListener('load', function() { add('load'); });
  window.addEventListener('pageshow', function(e) { add('pageshow persisted=' + e.persisted); });
  window.addEventListener('beforeunload', function(e) { add('beforeunload ' + e.constructor.name + ' cancelable=' + e.cancelable); });
  window.addEventListener('pagehide', function(e) { add('pagehide persisted=' + e.persisted); });
  window.addEventListener('unload', function() { add('unload'); });
  window.addEventListener('hashchange', function(e) { add('hashchange ' + e.oldURL.split('/').pop() + ' -> ' + e.newURL.split('/').pop()); });
  window.addEventListener('popstate', function(e) { add('popstate ' + JSON.stringify(e.state) + ' same=' + (e.state === history.state)); });
})();
</script>"""


def page(body=b""):
    return b"<!DOCTYPE html><html><head><title>p</title>" + LOGGER + b"</head><body>" + body + b"</body></html>"


def html(h, body, status=200, extra=()):
    h.respond(status, [("Content-Type", "text/html; charset=utf-8")] + list(extra), body)


def query(h):
    return parse_qs(urlsplit(h.path).query, keep_blank_values=True)


def echo(h):
    """The request in a page: method, query, content type, body and referrer, for form submissions."""
    def esc(s):
        return s.replace("&", "&amp;").replace("<", "&lt;")
    text = "method=%s\nquery=%s\nctype=%s\nbody=%s\nreferrer=%s\n" % (h.command, urlsplit(h.path).query, h.headers.get("Content-Type", ""), h.body.decode("latin-1"), (h.headers.get("Referer") or "").split("/nav/")[-1])
    html(h, b"<!DOCTYPE html><pre id=out>" + esc(text).encode("latin-1") + b"</pre>")


COUNTS = {}


def counted(h):
    """How many times this page was fetched for its query, so that a test sees reloads and history traversals."""
    key = urlsplit(h.path).query
    COUNTS[key] = COUNTS.get(key, 0) + 1
    html(h, b"<!DOCTYPE html><body>" + str(COUNTS[key]).encode() + b"</body>")


def slow_body(h):
    """Half the document, a pause, then the rest: the parser must run on the first half before the end arrives."""
    h.respond_chunked(200, [("Content-Type", "text/html; charset=utf-8")], [
        b"<!DOCTYPE html><p id=first>first</p><script>parent.partial = document.getElementById('first').textContent + '/' + document.readyState;</script>",
        b"<p id=second>second</p>"], delay=0.15)


PNG = bytes.fromhex("89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d49444154789c6360f8cfc00000030101009d5f5a640000000049454e44ae426082")
LONG = b"<div style='height:2000px'>tall</div>"

ROUTES = {
    "/nav/top.html": lambda h: html(h, b"<!DOCTYPE html><title>top</title>"),
    "/nav/blank.html": lambda h: html(h, b"<!DOCTYPE html><title>blank</title>"),
    "/nav/log.html": lambda h: html(h, page()),
    "/nav/other.html": lambda h: html(h, page(b"<p>other</p>")),
    "/nav/parent.html": lambda h: html(h, page(b"<iframe src='/nav/log.html?kid'></iframe>")),
    "/nav/tall.html": lambda h: html(h, page(LONG + b"<a name=named></a><div id=mid></div><div id='sp ace'></div><div id=caf%C3%A9></div>" + LONG + b"<div id=target>t</div>" + LONG)),
    "/nav/echo": echo,
    "/nav/counted": counted,
    "/nav/slow.html": slow_body,
    "/nav/redirect": lambda h: h.respond(302, [("Location", "/nav/log.html?redirected" + ("#" + query(h)["f"][0] if "f" in query(h) else ""))], b""),
    "/nav/nocontent": lambda h: h.respond(204, [], b""),
    "/nav/reset": lambda h: h.respond(205, [], b""),
    "/nav/notfound": lambda h: h.respond(404, [("Content-Type", "text/html")], b"<!DOCTYPE html><p id=nf>custom not found</p>"),
    "/nav/emptyerror": lambda h: h.respond(500, [("Content-Type", "text/html")], b""),
    "/nav/text.txt": lambda h: h.respond(200, [("Content-Type", "text/plain; charset=utf-8")], b"\nline <one> & more\nline two\n"),
    "/nav/data.json": lambda h: h.respond(200, [("Content-Type", "application/json")], b'{"a": 1}'),
    "/nav/style.css": lambda h: h.respond(200, [("Content-Type", "text/css")], b"p { color: red }"),
    "/nav/app.js": lambda h: h.respond(200, [("Content-Type", "text/javascript")], b"var a = 1 < 2;"),
    "/nav/pixel.png": lambda h: h.respond(200, [("Content-Type", "image/png")], PNG),
    "/nav/doc.xml": lambda h: h.respond(200, [("Content-Type", "application/xml")], b"<?xml version='1.0'?><root><kid>x</kid></root>"),
    "/nav/doc.xhtml": lambda h: h.respond(200, [("Content-Type", "application/xhtml+xml")], b"<html xmlns='http://www.w3.org/1999/xhtml'><head><title>x</title></head><body><p id='x'>xhtml</p></body></html>"),
    "/nav/doc.svg": lambda h: h.respond(200, [("Content-Type", "image/svg+xml")], b"<svg xmlns='http://www.w3.org/2000/svg' width='10' height='10'><rect width='10' height='10'/></svg>"),
    "/nav/binary": lambda h: h.respond(200, [("Content-Type", "application/x-unknown-thing")], b"\x00\x01\x02"),
    "/nav/attachment": lambda h: h.respond(200, [("Content-Type", "text/html"), ("Content-Disposition", "attachment; filename=a.html")], b"<p>x"),
    "/nav/refresh0": lambda h: html(h, b"<!DOCTYPE html><meta http-equiv=refresh content='0; url=/nav/log.html?refreshed'>"),
    "/nav/refresh5": lambda h: html(h, b"<!DOCTYPE html><meta http-equiv=refresh content='5; url=/nav/log.html?refreshed5'><p>waiting"),
    "/nav/refreshheader": lambda h: html(h, b"<!DOCTYPE html><p>header", extra=[("Refresh", "0; url=/nav/log.html?header")]),
    # HTML §4.2.5.3 "shared declarative refresh steps": a javascript: URL never runs, from the element or from the header.
    "/nav/refreshjs": lambda h: html(h, b"<!DOCTYPE html><meta http-equiv=refresh content='0; url=javascript:parent.refreshRan=1'><p id=stayed>meta"),
    "/nav/refreshjsheader": lambda h: html(h, b"<!DOCTYPE html><p id=stayed>header", extra=[("Refresh", "0; url=javascript:parent.refreshRan=1")]),
    # document.open on a blank frame while the parent is still parsing: the owner hears `load` before the parent's own.
    "/nav/openparsing": lambda h: html(h, b"""<!DOCTYPE html><iframe id=f></iframe><script>
      window.seen = [];
      addEventListener('load', function() { seen.push('parent load'); });
      var f = document.getElementById('f');
      f.addEventListener('load', function() { seen.push('owner load rs=' + document.readyState); });
      var d = f.contentDocument;
      d.open();
      d.write('<p>w</p><script>parent.seen.push("wrote " + (parent.document === document ? "self" : "parent reached"))<' + '/script>');
      d.close();
      seen.push('closed ' + d.readyState);
      </script>"""),
    # A javascript: URL in markup: no script is behind the navigation, and the parent's load waits for each frame.
    "/nav/jsframes": lambda h: html(h, b"""<!DOCTYPE html><script>window.seen = []; window.ran = 0; addEventListener('load', function() { seen.push('parent load'); });</script>
      <iframe id=a src="javascript:false" onload="seen.push('a')"></iframe>
      <iframe id=b src="javascript:void(0)" onload="seen.push('b')"></iframe>
      <iframe id=c src="javascript:;" onload="seen.push('c')"></iframe>
      <iframe id=d src="javascript:''" onload="seen.push('d')"></iframe>
      <iframe id=e src="javascript:parent.ran++;'<b>hello</b>'" onload="seen.push('e')"></iframe>"""),
    "/nav/jsframeset": lambda h: html(h, b"""<!DOCTYPE html><html><head><script>window.seen = []; window.ran = 0; addEventListener('load', function() { seen.push('parent load'); });</script></head>
      <frameset rows="*,*"><frame id=a src="javascript:void(0)" onload="seen.push('a')"><frame id=e src="javascript:parent.ran++;'<b>hello</b>'" onload="seen.push('e')"></frameset></html>"""),
    # HTML 8.4.1: open() and an implicit open from write() do nothing while the document unloads.
    "/nav/unloadopen": lambda h: html(h, b"""<!DOCTYPE html><title>t</title><p>orig</p><script>
      var q = new URLSearchParams(location.search), type = q.get('event'), method = q.get('method');
      addEventListener(type, function() {
        var result;
        try {
          var value = document[method]('<p>x</p>');
          result = value === document ? 'document' : String(value);
        } catch (e) { result = 'threw ' + e.name; }
        if (top.unloadSeen) top.unloadSeen.push(result + ' ' + document.readyState + ' ' + document.body.textContent);
      });
      </script>"""),
    "/nav/mailtoload": lambda h: html(h, b"<!DOCTYPE html><script>location.href = 'mailto:a@b.c';</script><p id=kept>kept"),
    "/nav/badpng.png": lambda h: h.respond(200, [("Content-Type", "image/png")], b"not an image"),
    "/nav/clip.mp4": lambda h: h.respond(200, [("Content-Type", "video/mp4")], b"not a video"),
}
