#!/usr/bin/env python3
"""Runs the apple-gallery probes with html_render and compares them with Chrome's answers.

  python3 tests/probes/apple-gallery/compare.py <build dir>

strings.js (on strings.html): DOMMatrix(string) cases; a case matches when both engines throw the same exception, or
both give the same is2D and every m11..m44 within 1e-6 (relative for large values).
gallery.js (on gallery.html, 800x600): the reduced apple.com gallery; every item box within 1 CSS px and the same
inline transform.
Chrome's answers are strings.chrome.json and gallery.chrome.json (tools/chrome/chrome_ref.mjs --probe <name>.js --out
<name>.chrome.json; gallery with --width 800 --height 600). KNOWN_GAPS lists cases expected to differ, with the
reason; they are reported but do not fail the run. Exit status: 0 when every other case matches.
"""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MEMCAP = "/Users/darren/cpp_html-wt/_tools/memcap.sh"
# Chrome clamps lengths to its layout range and numbers to float; the engine keeps the double.
KNOWN_GAPS = {
    "translate(1e10px)": "Chrome clamps the length to 33554428px",
    "translate(calc(infinity * 1px))": "Chrome clamps infinity to 33554428px; the engine's matrix drops a non-finite offset",
    "scale(1e40)": "Chrome clamps the factor to the float range",
}


def render(build, name, out, extra):
    cmd = [os.path.join(build, "apps/html_render/html_render"), os.path.join(HERE, name + ".html"), "--probe",
           os.path.join(HERE, name + ".js"), "--out", out] + extra
    if os.path.exists(MEMCAP):
        cmd = [MEMCAP, "-m", "1024", "-t", "120"] + cmd
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
    with open(out) as f:
        return json.load(f)


def close(a, b):
    return abs(a - b) <= 1e-6 * max(1.0, abs(a), abs(b))


def matrix_matches(ours, chrome):
    if "err" in chrome or "err" in ours:
        return ours.get("err") == chrome.get("err")
    return ours["is2D"] == chrome["is2D"] and all(close(a, b) for a, b in zip(ours["v"], chrome["v"]))


def box_matches(ours, chrome):
    return all(abs(a - b) <= 1 for a, b in zip(ours[:4], chrome[:4])) and ours[4] == chrome[4]


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    build = sys.argv[1]
    matched = total = 0
    failures = []
    gaps = []
    with tempfile.TemporaryDirectory() as tmp:
        for name, extra, same in (("strings", [], matrix_matches),
                                  ("gallery", ["--width", "800", "--height", "600"], box_matches)):
            with open(os.path.join(HERE, name + ".chrome.json")) as f:
                chrome = json.load(f)
            ours = render(build, name, os.path.join(tmp, name + ".json"), extra)
            for key, want in chrome.items():
                got = ours.get(key)
                ok = got is not None and same(got, want)
                if key in KNOWN_GAPS:
                    gaps.append("%s: %s (%s)" % (name, key, KNOWN_GAPS[key]))
                    continue
                total += 1
                if ok:
                    matched += 1
                else:
                    failures.append("%s: %r ours %s chrome %s" % (name, key, json.dumps(got), json.dumps(want)))
    for line in failures:
        print("MISMATCH " + line)
    for line in gaps:
        print("KNOWN GAP " + line)
    print("apple-gallery probes: %d/%d cases match Chrome (%d known gaps)" % (matched, total, len(gaps)))
    return 0 if matched == total else 1


if __name__ == "__main__":
    sys.exit(main())
