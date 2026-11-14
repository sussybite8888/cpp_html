#!/usr/bin/env python3
"""Renders the replaced-ratio probe pages with html_render and compares every [data-t] box with Chrome's answer.

  python3 tests/probes/replaced-ratio/compare.py <build dir> [--tolerance 1]

Each page <name>.html has Chrome's result in the chrome*.json named in PAGES (made by tools/chrome/chrome_ref.mjs with
probe.js, --width 800 --height 600). A case matches when width and height are both within the tolerance (CSS px).
KNOWN_GAPS lists cases that are expected to differ, with the reason; they are reported but do not fail the run.
Exit status: 0 when every other case matches.
"""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PAGES = [("ratio.html", "chrome.json"), ("ratio2.html", "chrome2.json"), ("ratio3.html", "chrome3.json"),
         ("ratio4.html", "chrome4.json")]
KNOWN_GAPS = {}
MEMCAP = "/Users/darren/cpp_html-wt/_tools/memcap.sh"


def render(build, page, out):
    cmd = [os.path.join(build, "apps/html_render/html_render"), os.path.join(HERE, page), "--probe",
           os.path.join(HERE, "probe.js"), "--out", out, "--width", "800", "--height", "600"]
    if os.path.exists(MEMCAP):
        cmd = [MEMCAP, "-m", "1024", "-t", "120"] + cmd
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
    with open(out) as f:
        return json.load(f)


def main():
    args = sys.argv[1:]
    tolerance = 1.0
    if "--tolerance" in args:
        i = args.index("--tolerance")
        tolerance = float(args[i + 1])
        del args[i:i + 2]
    if len(args) != 1:
        print(__doc__)
        return 2
    build = args[0]
    matched = total = 0
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        for page, chrome_name in PAGES:
            with open(os.path.join(HERE, chrome_name)) as f:
                chrome = json.load(f)
            ours = render(build, page, os.path.join(tmp, chrome_name))
            for key, want in chrome.items():
                total += 1
                got = ours.get(key)
                ok = got is not None and all(abs(g - w) <= tolerance for g, w in zip(got, want))
                if ok:
                    matched += 1
                elif key in KNOWN_GAPS:
                    print(f"known gap {page} {key}: ours {got} chrome {want} ({KNOWN_GAPS[key]})")
                else:
                    failures.append(f"{page} {key}: ours {got} chrome {want}")
    for line in failures:
        print("MISMATCH " + line)
    print(f"{matched}/{total} cases match Chrome within {tolerance}px")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
