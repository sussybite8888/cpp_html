#!/usr/bin/env python3
"""Reproducible page-load benchmark: record a page once, replay it offline, measure html_render on it.

  bench_load.py record  --binary B --snapshot DIR URL      capture URL and every subresource it loads into DIR
  bench_load.py run     --binary B --snapshot DIR URL [--runs 3] [--json out.json]
  bench_load.py file    --binary B PAGE.html [--runs 3]    a local page (tests/perf/*.html), no server
  bench_load.py serve   --snapshot DIR                     replay server only (prints its prefix)

How it works: html_render --replay-server http://127.0.0.1:PORT sends every http(s) request to
PORT/<scheme>/<host><path?query> (loader::NetworkThread::setTestReplayPrefix); the document keeps the original URLs, so
origins, cookies and CORS behave as on the live site. In `record` mode this server fetches each request upstream
(no redirects followed, content left encoded) and stores status, headers and body; in replay mode it answers only
from the snapshot (a request whose query string changed, a cache-buster, gets the stored entry of the same path).
Snapshots hold site content: keep them in a scratch directory, never in the repository.

Every html_render run goes through the memory cap (--memcap, default /Users/darren/cpp_html-wt/_tools/memcap.sh when
present) and writes --perf-stats; `run` reports the median of each metric over --runs runs.
"""

import argparse
import hashlib
import http.client
import http.server
import json
import os
import socketserver
import ssl
import statistics
import subprocess
import sys
import tempfile
import threading
import urllib.parse

HOP_BY_HOP = {"connection", "keep-alive", "proxy-connection", "transfer-encoding", "te", "trailer", "upgrade",
              "content-length", "host", "alt-svc", "strict-transport-security"}
DEFAULT_MEMCAP = "/Users/darren/cpp_html-wt/_tools/memcap.sh"


class Snapshot:
    def __init__(self, directory, recording):
        self.dir = directory
        self.recording = recording
        self.lock = threading.Lock()
        os.makedirs(os.path.join(directory, "bodies"), exist_ok=True)
        self.index_path = os.path.join(directory, "index.json")
        self.entries = {}
        if os.path.exists(self.index_path):
            with open(self.index_path) as f:
                self.entries = json.load(f)
        self.misses = []

    @staticmethod
    def key(method, url):
        return method + " " + url

    def store(self, method, url, status, reason, headers, body):
        digest = hashlib.sha256(body).hexdigest()[:32]
        path = os.path.join(self.dir, "bodies", digest)
        if not os.path.exists(path):
            with open(path, "wb") as f:
                f.write(body)
        with self.lock:
            self.entries[self.key(method, url)] = {"status": status, "reason": reason, "headers": headers,
                                                   "body": digest}
            with open(self.index_path, "w") as f:
                json.dump(self.entries, f, indent=0, sort_keys=True)

    def lookup(self, method, url):
        e = self.entries.get(self.key(method, url))
        if e is None and method != "GET":
            e = self.entries.get(self.key("GET", url))
        if e is None:
            # Cache-busters and per-run tokens: the same path, the longest common query prefix.
            base = url.split("?", 1)[0]
            best, best_len = None, -1
            for k, v in self.entries.items():
                m, u = k.split(" ", 1)
                if m != method or u.split("?", 1)[0] != base:
                    continue
                n = next((i for i, (x, y) in enumerate(zip(u, url)) if x != y), min(len(u), len(url)))
                if n > best_len:
                    best, best_len = v, n
            e = best
        if e is None:
            self.misses.append(url)
            return None
        with open(os.path.join(self.dir, "bodies", e["body"]), "rb") as f:
            return e["status"], e["reason"], e["headers"], f.read()


def make_handler(snapshot):
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *args):
            pass

        def original_url(self):
            parts = self.path.lstrip("/").split("/", 2)
            if len(parts) < 2 or parts[0] not in ("http", "https"):
                return None
            rest = parts[2] if len(parts) > 2 else ""
            return parts[0] + "://" + parts[1] + "/" + rest

        def handle_any(self):
            url = self.original_url()
            length = int(self.headers.get("Content-Length") or 0)
            body = self.rfile.read(length) if length else b""
            if url is None:
                return self.reply(400, "Bad Request", [], b"")
            if snapshot.recording:
                try:
                    status, reason, headers, data = self.fetch_upstream(url, body)
                except Exception as e:  # network failure: answer like one, record nothing
                    sys.stderr.write("record: %s failed: %s\n" % (url, e))
                    return self.reply(502, "Bad Gateway", [], b"")
                snapshot.store(self.command, url, status, reason, headers, data)
                return self.reply(status, reason, headers, data)
            hit = snapshot.lookup(self.command, url)
            if hit is None:
                return self.reply(404, "Not Found", [["content-type", "text/plain"]], b"not in snapshot")
            return self.reply(*hit)

        def fetch_upstream(self, url, body):
            u = urllib.parse.urlsplit(url)
            port = u.port or (443 if u.scheme == "https" else 80)
            if u.scheme == "https":
                conn = http.client.HTTPSConnection(u.hostname, port, timeout=30,
                                                   context=ssl.create_default_context())
            else:
                conn = http.client.HTTPConnection(u.hostname, port, timeout=30)
            headers = {k: v for k, v in self.headers.items() if k.lower() not in HOP_BY_HOP}
            headers["Host"] = u.netloc
            target = (u.path or "/") + ("?" + u.query if u.query else "")
            conn.request(self.command, target, body=body if body else None, headers=headers)
            r = conn.getresponse()
            data = r.read()
            out = [[k, v] for k, v in r.getheaders() if k.lower() not in HOP_BY_HOP]
            conn.close()
            return r.status, r.reason, out, data

        def reply(self, status, reason, headers, data):
            self.send_response(status, reason)
            for k, v in headers:
                if k.lower() not in HOP_BY_HOP:
                    self.send_header(k, v)
            no_body = self.command == "HEAD" or status in (204, 304) or 100 <= status < 200
            self.send_header("Content-Length", "0" if no_body else str(len(data)))
            self.end_headers()
            if not no_body:
                self.wfile.write(data)

        do_GET = do_POST = do_HEAD = do_PUT = do_DELETE = do_OPTIONS = do_PATCH = handle_any

    return Handler


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def start_server(snapshot):
    server = Server(("127.0.0.1", 0), make_handler(snapshot))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, "http://127.0.0.1:%d" % server.server_address[1]


def run_render(args, target, prefix, stats_path):
    cmd = []
    if args.memcap and os.path.exists(args.memcap):
        cmd = [args.memcap, "-m", str(args.memcap_mb)]
    cmd += [args.binary, target, "--timeout", str(args.timeout), "--perf-stats", stats_path, "--log-level", "error", "--deterministic"]
    if prefix:
        cmd += ["--replay-server", prefix]
    if args.png:
        cmd += ["-o", args.png]
    proc = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if proc.returncode not in (0, 3):
        sys.stderr.write("html_render exited %d: %s\n" % (proc.returncode, proc.stderr[-2000:]))
    if not os.path.exists(stats_path):
        return None
    with open(stats_path) as f:
        return json.load(f)


def measure(args, target, prefix):
    runs = []
    with tempfile.TemporaryDirectory() as tmp:
        for i in range(args.runs):
            r = run_render(args, target, prefix, os.path.join(tmp, "stats%d.json" % i))
            if r:
                runs.append(r)
    if not runs:
        return None
    med = {}
    for k in runs[0]:
        vals = [r[k] for r in runs if isinstance(r.get(k), (int, float)) and not isinstance(r.get(k), bool)]
        if vals:
            med[k] = statistics.median(vals)
    med["runs"] = len(runs)
    return med


COLUMNS = [("wallMs", "wall"), ("engineCpuMs", "cpu"), ("recalcMs", "style"), ("recalcs", "#recalc"),
           ("forcedRecalcs", "#forced"), ("elementsRestyled", "restyled"), ("pseudoResolves", "pseudo"),
           ("sheetUpdateMs", "sheets"), ("sheetUpdates", "#sheets"), ("rulesIndexed", "rules idx"),
           ("layoutMs", "layout"), ("layoutTreeMs", "ltree"), ("prePaintMs", "prepaint"), ("paintMs", "paint"),
           ("otherMs", "other")]


def print_row(name, med):
    if med is None:
        print("%-28s  (no result)" % name)
        return
    cells = []
    for key, _ in COLUMNS:
        v = med.get(key, 0)
        cells.append("%9.0f" % v if not key.endswith("Ms") else "%9.1f" % v)
    print("%-28s %s" % (name[:28], " ".join(cells)))


def print_header():
    print("%-28s %s" % ("page", " ".join("%9s" % c for _, c in COLUMNS)))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("mode", choices=["record", "run", "file", "serve"])
    p.add_argument("target", nargs="*", help="URL(s) (record/run) or HTML file(s) (file)")
    p.add_argument("--binary", default="build/apps/html_render/html_render")
    p.add_argument("--snapshot", help="snapshot directory (one per page)")
    p.add_argument("--runs", type=int, default=3)
    p.add_argument("--timeout", type=float, default=60)
    p.add_argument("--memcap", default=DEFAULT_MEMCAP)
    p.add_argument("--memcap-mb", type=int, default=1500)
    p.add_argument("--png", help="also write a screenshot (last run)")
    p.add_argument("--json", help="write the medians as JSON")
    args = p.parse_args()

    results = {}
    if args.mode == "serve":
        server, prefix = start_server(Snapshot(args.snapshot, recording=False))
        print(prefix, flush=True)
        try:
            threading.Event().wait()
        except KeyboardInterrupt:
            server.shutdown()
        return 0
    if args.mode == "file":
        print_header()
        for t in args.target:
            results[t] = measure(args, os.path.abspath(t), None)
            print_row(os.path.basename(t), results[t])
    else:
        if not args.snapshot or len(args.target) != 1:
            p.error("record and run take one URL and --snapshot DIR")
        snapshot = Snapshot(args.snapshot, recording=args.mode == "record")
        server, prefix = start_server(snapshot)
        try:
            if args.mode == "record":
                args.runs = 1
                r = run_render(args, args.target[0], prefix, os.path.join(args.snapshot, "record-stats.json"))
                print("recorded %d entries into %s (load wall %.0f ms)" %
                      (len(snapshot.entries), args.snapshot, r["wallMs"] if r else -1))
            else:
                print_header()
                results[args.target[0]] = measure(args, args.target[0], prefix)
                print_row(args.target[0].split("//", 1)[-1], results[args.target[0]])
                if snapshot.misses:
                    print("  %d requests not in the snapshot (404), e.g. %s" % (len(snapshot.misses),
                                                                               snapshot.misses[0][:120]))
        finally:
            server.shutdown()
    if args.json:
        with open(args.json, "w") as f:
            json.dump(results, f, indent=1, sort_keys=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
