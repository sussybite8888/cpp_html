#!/usr/bin/env python3
"""Downloads the Unicode algorithm conformance files that are not vendored (ARCHITECTURE.md section 17).

The files are large and only used by the unicode conformance runners
(tests/conformance/unicode_break, tests/conformance/unicode_bidi_norm), so they are
fetched on demand into <build>/testdata/unicode instead of being checked in (line
budget). A curated sample of each lives in src/unicode/test/data/ and always runs.

usage: fetch_test_data.py [--out DIR] [--build DIR] [--list] [--force] [--timeout S]

  --out DIR     destination (default <build>/testdata/unicode)
  --build DIR   build directory (default $CPP_HTML_BUILD_DIR, then ./build)
  --list        print the table (name, URL, destination) and exit
  --force       download even when the file already exists

Offline (no network, DNS failure, HTTP error) is not an error: the script reports what it
could not fetch and exits 0, so CI-less local builds keep working. Exit 2 only for bad usage.
Files are written atomically and never overwritten by a partial download.
"""

import argparse
import os
import sys
import urllib.error
import urllib.request

import re


def ucd_base():
    """The UCD directory of the vendored version (third_party/unicode/VERSION starts "Unicode X.Y.Z"), so the downloaded
    conformance files always match the tables generated from third_party/unicode; `latest` only when no version is found."""
    try:
        here = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(here, "..", "third_party", "unicode", "VERSION"), "r", encoding="utf-8") as f:
            m = re.match(r"\s*Unicode\s+(\d+\.\d+\.\d+)", f.read(256))
        if m:
            return "https://www.unicode.org/Public/%s/ucd/" % m.group(1)
    except OSError:
        pass
    return "https://www.unicode.org/Public/UCD/latest/ucd/"


UCD_BASE = ucd_base()

# name -> path under UCD_BASE.
FILES = {
    "LineBreakTest.txt": "auxiliary/LineBreakTest.txt",
    "GraphemeBreakTest.txt": "auxiliary/GraphemeBreakTest.txt",
    "WordBreakTest.txt": "auxiliary/WordBreakTest.txt",
    "SentenceBreakTest.txt": "auxiliary/SentenceBreakTest.txt",
    "BidiTest.txt": "BidiTest.txt",
    "BidiCharacterTest.txt": "BidiCharacterTest.txt",
    "NormalizationTest.txt": "NormalizationTest.txt",
}


def download(url, dest, timeout):
    """Fetches url into dest atomically. Returns None on success or an error string."""
    req = urllib.request.Request(url, headers={"User-Agent": "cpp_html-fetch-test-data/1"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            if resp.status != 200:
                return "HTTP %d" % resp.status
            data = resp.read()
    except urllib.error.HTTPError as e:
        return "HTTP %d" % e.code
    except (urllib.error.URLError, OSError, ValueError) as e:
        return str(getattr(e, "reason", e))
    if not data:
        return "empty response"
    tmp = dest + ".part"
    try:
        with open(tmp, "wb") as f:
            f.write(data)
        os.replace(tmp, dest)
    except OSError as e:
        return "cannot write %s: %s" % (dest, e)
    return None


def main():
    ap = argparse.ArgumentParser(description="Fetch non-vendored Unicode conformance test files")
    ap.add_argument("--out", default=None)
    ap.add_argument("--build", default=None)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--timeout", type=float, default=30.0)
    args = ap.parse_args()

    build = args.build or os.environ.get("CPP_HTML_BUILD_DIR") or "build"
    out = args.out or os.path.join(build, "testdata", "unicode")

    if args.list:
        for name, rel in FILES.items():
            print("%-24s %s -> %s" % (name, UCD_BASE + rel, os.path.join(out, name)))
        return 0

    try:
        os.makedirs(out, exist_ok=True)
    except OSError as e:
        sys.stderr.write("fetch_test_data: cannot create %s: %s\n" % (out, e))
        return 0 if os.environ.get("CPP_HTML_OFFLINE") else 2

    if os.environ.get("CPP_HTML_OFFLINE"):
        print("fetch_test_data: CPP_HTML_OFFLINE set; nothing downloaded")
        return 0

    fetched = present = 0
    for name, rel in FILES.items():
        dest = os.path.join(out, name)
        if os.path.exists(dest) and os.path.getsize(dest) > 0 and not args.force:
            present += 1
            continue
        error = download(UCD_BASE + rel, dest, args.timeout)
        if error is None:
            fetched += 1
            print("fetch_test_data: fetched %s" % name)
        else:
            print("fetch_test_data: could not fetch %s (%s)" % (name, error))
            if "Name or service not known" in error or "nodename nor servname" in error or "Network is unreachable" in error \
                    or "timed out" in error:
                print("fetch_test_data: offline; skipping the remaining files (conformance runners fall back to the sample data)")
                break
    unavailable = len(FILES) - fetched - present
    print("fetch_test_data: %d fetched, %d already present, %d unavailable (destination %s)" % (fetched, present, unavailable, out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
