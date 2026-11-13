#!/usr/bin/env python3
"""Framework test apps (tests/data/apps/{react,vue,next}) in cpp_html and in Chrome, side by side (stdlib only).

  run_apps.py [--app react|vue|next] [--engine ours|chrome|both] [--out DIR] [--strict] [--render PATH]

Serves each app's committed build output from a local HTTP server (started and stopped in here), loads
<url>?selftest in html_render ("ours") and tools/chrome/chrome_ref.mjs ("chrome"), waits for window.__appTest.done,
screenshots the plain page and runs a real-input scenario (click the counter, click the text field, type "hello").
Every child process runs under _tools/memcap.sh. Exit 1 if any check fails in Chrome (the test itself is broken);
failures of our engine only set exit 1 with --strict. Output: a table, DIR/summary.json and DIR/<app>-<engine>.png.
"""
import argparse, json, os, shutil, subprocess, sys, tempfile, threading
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APPS = {"react": ("dist", True), "vue": ("dist", True), "next": ("out", False)}  # name: (output dir, SPA fallback)
MIME = {".js": "text/javascript", ".mjs": "text/javascript", ".json": "application/json", ".css": "text/css",
        ".txt": "text/plain", ".woff2": "font/woff2", ".html": "text/html", ".svg": "image/svg+xml", ".map": "application/json"}
DEFAULT_RENDER = "/Users/darren/cpp_html/build-gate/apps/html_render/html_render"
MEMCAP = os.path.join(os.path.dirname(ROOT), "_tools", "memcap.sh")
if not os.path.exists(MEMCAP):
    MEMCAP = "/Users/darren/cpp_html-wt/_tools/memcap.sh"

SELFTEST_PROBE = """const t0 = Date.now();
while (Date.now() - t0 < 15000 && !(window.__appTest && window.__appTest.done)) await new Promise(r => setTimeout(r, 100));
const t = window.__appTest || null;
return t && {done: t.done, passed: t.passed, failed: t.failed, results: t.results, errors: t.errors, title: document.title};"""
INPUT_PROBE = """const t0 = Date.now();
const val = () => { const e = document.querySelector('#text'); return e ? e.value : null; };
while (Date.now() - t0 < 3000 && val() !== 'hello') await new Promise(r => setTimeout(r, 50));
const q = (s) => { const e = document.querySelector(s); return e ? e.textContent.trim() : null; };
return {count: q('#count-val'), value: val(), echo: q('#echo')};"""
# The two controls sit in a position:fixed strip: button x 0..120, input x 120..360, both y 80..120.
def key(ch):
    return [{"type": "keyDown", "key": ch, "text": ch}, {"type": "keyUp", "key": ch}]
INPUT_EVENTS = ([{"type": "wait", "ms": 200}, {"type": "mouseMoved", "x": 60, "y": 100},
                 {"type": "mousePressed", "x": 60, "y": 100, "button": "left", "clickCount": 1},
                 {"type": "mouseReleased", "x": 60, "y": 100, "button": "left", "clickCount": 1},
                 {"type": "mouseMoved", "x": 240, "y": 100},
                 {"type": "mousePressed", "x": 240, "y": 100, "button": "left", "clickCount": 1},
                 {"type": "mouseReleased", "x": 240, "y": 100, "button": "left", "clickCount": 1}]
                + [e for c in "hello" for e in key(c)] + [{"type": "wait", "ms": 200}])


class Handler(SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def translate_path(self, path):
        root, spa = self.server.app
        p = path.split("?")[0].split("#")[0]
        full = os.path.normpath(os.path.join(root, p.lstrip("/")))
        if not full.startswith(root):
            return os.path.join(root, "404")
        if os.path.isdir(full):
            full = os.path.join(full, "index.html")
        if not os.path.exists(full) and spa and not os.path.splitext(p)[1]:
            full = os.path.join(root, "index.html")
        return full

    def guess_type(self, path):
        return MIME.get(os.path.splitext(path)[1].lower(), "application/octet-stream")

    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


def serve(app):
    srv = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    srv.app = (os.path.join(ROOT, "tests/data/apps", app, APPS[app][0]), APPS[app][1])
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv


def run(cmd, mem=1500, secs=180):
    r = subprocess.run([MEMCAP, "-m", str(mem), "-t", str(secs)] + cmd, capture_output=True, text=True)
    return r.returncode, (r.stdout or "") + (r.stderr or "")


def drive(engine, render, url, outdir, tag):
    """Run the three scenarios for one engine; returns {selftest, input, log, png}."""
    base = [render] if engine == "ours" else ["node", os.path.join(ROOT, "tools/chrome/chrome_ref.mjs")]
    w = lambda name, text: (open(os.path.join(outdir, name), "w").write(text), os.path.join(outdir, name))[1]
    res, logs = {}, []
    png = os.path.join(outdir, tag + ".png")
    def probe(page, probe_src, name, extra=()):
        pf, of = w(f"{tag}-{name}.probe.js", probe_src), os.path.join(outdir, f"{tag}-{name}.json")
        if os.path.exists(of):
            os.remove(of)
        code, out = run(base + [page, "--probe", pf, "--out", of, "--real-time", "--timeout", "40", "--settle-ms", "300",
                                "--log-level", "info"] + list(extra))
        logs.append(f"--- {name} (exit {code})\n{out}")
        try:
            return json.load(open(of))
        except Exception as e:
            return {"_error": f"no result ({e}); exit {code}"}
    res["selftest"] = probe(url + "?selftest", SELFTEST_PROBE, "selftest")
    code, out = run(base + [url, "-o", png, "--settle-ms", "500", "--log-level", "info"])
    logs.append(f"--- screenshot (exit {code})\n{out}")
    ev = w(f"{tag}-input-events.json", json.dumps(INPUT_EVENTS))
    res["input"] = probe(url, INPUT_PROBE, "input", ["--input", ev])
    res["log"], res["png"] = "\n".join(logs), png
    open(os.path.join(outdir, tag + ".log"), "w").write(res["log"])
    return res


def unwrap(r):
    """Probe outputs may be the value itself or wrapped; return the value dict."""
    if isinstance(r, dict) and "result" in r and "results" not in r:
        r = r["result"]
    return r if isinstance(r, dict) else {"_error": "unexpected probe output"}


def checks(res):
    """{check name: (pass, detail)} for one engine's results."""
    out = {}
    st = unwrap(res["selftest"])
    if "results" in st:
        for c in st["results"]:
            out[c["name"]] = (c["pass"], c["detail"])
        out["page-errors"] = (not st.get("errors"), "; ".join(st.get("errors") or []) or "none")
        out["title"] = (not st.get("failed"), st.get("title", ""))
    else:
        out["selftest-ran"] = (False, st.get("_error") or "window.__appTest missing or no result")
    inp = unwrap(res["input"])
    out["real-input"] = (inp.get("count") == "1" and inp.get("value") == "hello",
                         f"count={inp.get('count')} value={inp.get('value')} echo={inp.get('echo')}" if "_error" not in inp else inp["_error"])
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--app", choices=list(APPS))
    ap.add_argument("--engine", choices=["ours", "chrome", "both"], default="both")
    ap.add_argument("--out")
    ap.add_argument("--strict", action="store_true", help="exit 1 when our engine fails a check too")
    ap.add_argument("--render", default=os.environ.get("HTML_RENDER", DEFAULT_RENDER))
    a = ap.parse_args()
    outdir = a.out or tempfile.mkdtemp(prefix="run_apps_")
    os.makedirs(outdir, exist_ok=True)
    engines = ["chrome", "ours"] if a.engine == "both" else [a.engine]
    summary, broken, ours_fail = {}, False, False
    for app in [a.app] if a.app else list(APPS):
        if not os.path.isdir(os.path.join(ROOT, "tests/data/apps", app, APPS[app][0])):
            print(f"{app}: no built output, skipped"); continue
        srv = serve(app)
        url = f"http://127.0.0.1:{srv.server_address[1]}/"
        per = {}
        try:
            for eng in engines:
                per[eng] = drive(eng, a.render, url, outdir, f"{app}-{eng}")
        finally:
            srv.shutdown(); srv.server_close()
        table = {e: checks(per[e]) for e in engines}
        names = list(dict.fromkeys(n for e in engines for n in table[e]))
        print(f"\n== {app}  ({url})")
        print(f"{'check':24} " + " ".join(f"{e:7}" for e in engines) + "  detail (ours, else chrome)")
        for n in names:
            cell = lambda e: ("PASS" if table[e][n][0] else "FAIL") if n in table[e] else "-"
            det = next((table[e][n][1] for e in reversed(engines) if n in table[e] and (not table[e][n][0] or e == engines[-1])), "")
            print(f"{n:24} " + " ".join(f"{cell(e):7}" for e in engines) + "  " + det[:90])
        for e in engines:
            c = table[e]; tot = len([n for n in c if n not in ("page-errors", "title")])
            ok = len([n for n in c if c[n][0] and n not in ("page-errors", "title")])
            print(f"  {e}: PASS {ok}/{tot}" + ("" if ok == tot else "  (FAIL)"))
        if "chrome" in table and not all(v[0] for v in table["chrome"].values()):
            broken = True
        if "ours" in table and not all(v[0] for v in table["ours"].values()):
            ours_fail = True
        summary[app] = {e: {"checks": {n: {"pass": v[0], "detail": v[1]} for n, v in table[e].items()},
                            "png": per[e]["png"], "log": per[e]["log"]} for e in engines}
    json.dump(summary, open(os.path.join(outdir, "summary.json"), "w"), indent=1)
    print(f"\noutput: {outdir} (summary.json, PNGs, logs)")
    if broken:
        print("Chrome failed a check: the test app itself is broken"); return 1
    return 1 if (a.strict and ours_fail) else 0


if __name__ == "__main__":
    sys.exit(main())
