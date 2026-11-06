#!/usr/bin/env python3
"""Runs every tests/bindings/fetch/*.js with `html_render <server>/fx/page.html --script-test <file>` against
tools/http_test_server.py. Fails when a file exits non-zero or prints no PASS line (as cmake/RunScriptTests.cmake)."""
import argparse, glob, os, subprocess, sys, threading


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--html-render", required=True)
    ap.add_argument("--source-dir", required=True)
    ap.add_argument("--curl", default="ON")
    ap.add_argument("--only", default="")
    a = ap.parse_args()
    here = os.path.dirname(os.path.abspath(__file__))
    files = sorted(glob.glob(os.path.join(here, "*.js")))
    if a.only:
        files = [f for f in files if a.only in os.path.basename(f)]
    curl = a.curl.upper() in ("ON", "1", "TRUE", "YES")
    if not files:
        print("no test files")
        return 1
    if not curl:  # the page itself is served over http, which needs libcurl
        print("bindings_fetch skipped: built without libcurl")
        return 0
    server = subprocess.Popen([sys.executable, "-I", os.path.join(a.source_dir, "tools", "http_test_server.py"), "--port", "0"],
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    try:
        line = server.stdout.readline()
        if not line.startswith("PORT "):
            print("http_test_server.py did not start: %r" % line)
            return 1
        port = int(line.split()[1])
        failed, ran = [], 0
        for f in files:
            name = os.path.basename(f)
            r = subprocess.run([a.html_render, "http://127.0.0.1:%d/fx/page.html" % port, "--script-test", f],
                               capture_output=True, text=True, timeout=300)
            print("=== %s (exit %d)\n%s%s" % (name, r.returncode, r.stdout, r.stderr))
            ran += 1
            if r.returncode != 0:
                failed.append("%s: exit %d" % (name, r.returncode))
            elif "PASS" not in r.stdout:
                failed.append("%s: printed no PASS line" % name)
        if failed:
            print("script tests failed:\n  " + "\n  ".join(failed))
            return 1
        print("%d script test file(s) passed" % ran)
        return 0
    finally:
        try:
            server.stdin.close()
        except Exception:
            pass
        server.terminate()


if __name__ == "__main__":
    sys.exit(main())
