#!/usr/bin/env python3
"""CTest restyle_equivalence: the incremental style work of perf-load (sheets indexed in place, sheet invalidation by
rule keys, pseudo-elements skipped without content, the :root and :is() buckets, the ancestor filter before matching,
web font refreshes) must give the styles a full restyle gives. Each tests/perf/restyle/*.html page sets
window.scenario = {mutate(), expect()?}; restyle/probe.js (html_render --probe) mutates it after the first frame,
snapshots every element's and pseudo-element's computed style and box, restyles everything (every sheet disabled for
a frame, then enabled) and compares. expect() lists failures of values a full restyle cannot check (quirks matching).

  restyle_equivalence.py <html_render> [page.html ...]     (default: every tests/perf/restyle/*.html)
"""

import glob
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "restyle")


def run(render, page, out):
    cmd = [render, page, "--probe", os.path.join(HERE, "probe.js"), "--out", out, "--deterministic",
           "--log-level", "error", "--timeout", "30"]
    proc = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=180)
    if proc.returncode != 0:
        return None, "html_render exited %d: %s" % (proc.returncode, proc.stderr[-500:])
    with open(out) as f:
        return json.load(f), None


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    render = sys.argv[1]
    pages = sys.argv[2:] or sorted(glob.glob(os.path.join(HERE, "*.html")))
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for page in pages:
            name = os.path.basename(page)
            result, error = run(render, os.path.abspath(page), os.path.join(tmp, "result.json"))
            if result is None:
                print("FAIL %s: %s" % (name, error))
                failures += 1
                continue
            problems = list(result.get("failures", [])) + list(result.get("differences", []))
            if result.get("entries", 0) == 0:
                problems.append("no elements")
            for p in problems[:20]:
                print("FAIL %s: %s" % (name, p))
            failures += bool(problems)
            if not problems:
                print("PASS %s: %d styles and boxes equal a full restyle" % (name, result["entries"]))
    print("restyle_equivalence: %d failing page(s)" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
