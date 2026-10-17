#!/usr/bin/env python3
"""cpp_html line budget (ARCHITECTURE.md section 18, WORKPLAN.md rule 7).

Counts physical lines of every checked-in text file (git ls-files, plus untracked
files that are not ignored; without git, a directory walk that skips build
directories) and reports three groups:

  engine     src/, apps/, tools/, cmake/, tests/ (except tests/data/) and the
             non-Markdown top-level files (CMakeLists.txt, .gitignore, ...)
  vendored   code under third_party/ (.c .h .cc .cpp .py .js): counted
  data       everything else under third_party/, plus tests/data/: reported, NOT counted
  generated  <build>/generated (informational: not checked in, not counted)

Files under docs/ and top-level Markdown are reported as "other" and not counted.
Binary files (a NUL byte in the first 8 KiB) are skipped.

The hard budget counts CODE only: engine + vendored code < 1,000,000 (exit code 1 when exceeded).

usage:
  loc.py [--root DIR] [--generated DIR] [--json] [--budget N]
      print the three groups and the budget check
  loc.py --diff [REF] [--package ID] [--json]
      lines added/removed since REF (default: $(git merge-base HEAD main)),
      committed and uncommitted (untracked files count as added), per group and
      for the whole change; --package ID compares the engine+vendored+generated
      delta with that package's est_loc from WORKPLAN.md (110% rule)
  loc.py --projection [--merged id,id,...] [--limit N] [--json]
      measured engine + vendored code + the est_loc of every package not in --merged
      (WORKPLAN.md section 1); exit code 1 when above the cumulative gate (default 980,000)
"""

import argparse
import json
import os
import re
import subprocess
import sys

ENGINE_DIRS = ("src", "apps", "tools", "cmake", "tests")
DATA_PREFIXES = ("tests/data/",)
VENDORED_PREFIX = "third_party/"
VENDORED_CODE_EXTS = (".c", ".h", ".cc", ".cpp", ".py", ".js")
SKIP_DIRS = {".git", "node_modules", "__pycache__", ".DS_Store"}
BUDGET = 1_000_000
GATE = 980_000


# --- classification --------------------------------------------------------------

def classify(rel):
    """Returns 'vendored' (code), 'data', 'engine' or 'other' for a repo-relative path."""
    if rel.startswith(DATA_PREFIXES):
        return "data"
    if rel.startswith(VENDORED_PREFIX):
        return "vendored" if rel.lower().endswith(VENDORED_CODE_EXTS) else "data"
    first = rel.split("/", 1)[0]
    if first in ENGINE_DIRS:
        return "engine"
    if "/" not in rel and not rel.lower().endswith(".md"):
        return "engine"  # top-level build files
    return "other"


def is_ignored_dir(name, top_level):
    """Directory walk fallback: build output is skipped at the repository top level only."""
    if name in SKIP_DIRS:
        return True
    return top_level and (name.startswith("build-") or name.startswith("cmake-build-") or name in ("build", "out", "generated"))


# --- file enumeration ----------------------------------------------------------------

def run_git(root, *args):
    return subprocess.run(["git", "-C", root] + list(args), capture_output=True, text=True)


def is_git_repo(root):
    try:
        r = run_git(root, "rev-parse", "--is-inside-work-tree")
    except OSError:
        return False
    return r.returncode == 0 and r.stdout.strip() == "true"


def list_files(root):
    """Repo-relative paths of checked-in (and untracked-but-not-ignored) files."""
    if is_git_repo(root):
        r = run_git(root, "ls-files", "-z", "--cached", "--others", "--exclude-standard")
        if r.returncode == 0:
            files = [p for p in r.stdout.split("\0") if p]
            return sorted(p for p in files if os.path.isfile(os.path.join(root, p)))
    out = []
    for d, dirs, fs in os.walk(root):
        top = os.path.abspath(d) == os.path.abspath(root)
        dirs[:] = sorted(x for x in dirs if not is_ignored_dir(x, top))
        for f in fs:
            if f == ".DS_Store":
                continue
            out.append(os.path.relpath(os.path.join(d, f), root).replace(os.sep, "/"))
    return sorted(out)


def count_lines_bytes(data):
    """Physical lines: newline count, plus one for a final line without newline. None for binary."""
    if b"\0" in data[:8192]:
        return None
    n = data.count(b"\n")
    if data and not data.endswith(b"\n"):
        n += 1
    return n


def count_file(path):
    try:
        with open(path, "rb") as f:
            return count_lines_bytes(f.read())
    except OSError:
        return None


# --- measurement -----------------------------------------------------------------------

def measure(root, generated=None):
    groups = {"engine": 0, "vendored": 0, "data": 0, "other": 0}
    files = {"engine": 0, "vendored": 0, "data": 0, "other": 0}
    by_top = {}
    for rel in list_files(root):
        n = count_file(os.path.join(root, rel))
        if n is None:
            continue
        g = classify(rel)
        groups[g] += n
        files[g] += 1
        if g not in ("other", "data"):
            top = rel.split("/", 1)[0] if "/" in rel else "(top level)"
            by_top[top] = by_top.get(top, 0) + n
    gen_lines = gen_files = 0
    if generated and os.path.isdir(generated):
        for d, _, fs in os.walk(generated):
            for f in fs:
                n = count_file(os.path.join(d, f))
                if n is not None:
                    gen_lines += n
                    gen_files += 1
    return {
        "engine": groups["engine"], "vendored": groups["vendored"], "generated": gen_lines,
        "data": groups["data"], "other": groups["other"],
        "total": groups["engine"] + groups["vendored"],
        "files": {"engine": files["engine"], "vendored": files["vendored"], "data": files["data"], "generated": gen_files, "other": files["other"]},
        "byTopLevel": dict(sorted(by_top.items(), key=lambda kv: -kv[1])),
    }


# --- WORKPLAN package table ---------------------------------------------------------------

def read_packages(root):
    """[(id, wave, est_loc)] from the WORKPLAN.md section 1 table."""
    path = os.path.join(root, "WORKPLAN.md")
    packages = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            if line.startswith("## 2."):
                break
            cells = [c.strip() for c in line.strip().strip("|").split("|")]
            if len(cells) >= 9 and cells[0].isdigit() and re.fullmatch(r"[a-z0-9][a-z0-9-]*", cells[1]):
                est = int(cells[6].replace(",", ""))
                packages.append((cells[1], cells[2], est))
    return packages


# --- diff ---------------------------------------------------------------------------------------

def default_base(root):
    r = run_git(root, "merge-base", "HEAD", "main")
    if r.returncode != 0:
        raise SystemExit("loc.py: cannot determine $(git merge-base HEAD main): %s" % r.stderr.strip())
    return r.stdout.strip()


def diff_stats(root, ref):
    """Per-file (added, removed) between `ref` and the working tree, including untracked files."""
    r = run_git(root, "diff", "--numstat", "-z", ref, "--")
    if r.returncode != 0:
        raise SystemExit("loc.py: git diff failed: %s" % r.stderr.strip())
    stats = {}
    parts = r.stdout.split("\0")
    i = 0
    while i < len(parts):
        entry = parts[i]
        i += 1
        if not entry:
            continue
        fields = entry.split("\t")
        if len(fields) < 3:
            continue
        added, removed, path = fields[0], fields[1], fields[2]
        if path == "":  # rename: the next two NUL-separated fields are old and new path
            i += 1
            path = parts[i]
            i += 1
        if added == "-":  # binary
            continue
        stats[path] = [int(added), int(removed)]
    u = run_git(root, "ls-files", "-z", "--others", "--exclude-standard")
    for path in (p for p in u.stdout.split("\0") if p):
        n = count_file(os.path.join(root, path))
        if n:
            stats[path] = [n, 0]
    return stats


def diff_report(root, ref):
    stats = diff_stats(root, ref)
    groups = {"engine": [0, 0, 0], "vendored": [0, 0, 0], "data": [0, 0, 0], "other": [0, 0, 0]}
    for path, (a, r) in stats.items():
        g = groups[classify(path)]
        g[0] += a
        g[1] += r
        g[2] += 1
    counted_added = groups["engine"][0] + groups["vendored"][0]
    counted_removed = groups["engine"][1] + groups["vendored"][1]
    return {
        "base": ref,
        "groups": {k: {"added": v[0], "removed": v[1], "net": v[0] - v[1], "files": v[2]} for k, v in groups.items()},
        "added": counted_added, "removed": counted_removed, "net": counted_added - counted_removed,
    }


# --- main ---------------------------------------------------------------------------------------

def main():
    ap = argparse.ArgumentParser(description="cpp_html line budget", add_help=True)
    ap.add_argument("--root", default=None, help="repository root (default: the parent of tools/)")
    ap.add_argument("--generated", default=None, help="generated-code directory to report (informational)")
    ap.add_argument("--json", action="store_true", help="machine-readable output")
    ap.add_argument("--budget", type=int, default=BUDGET, help="hard budget for engine + vendored (default 1,000,000)")
    ap.add_argument("--diff", nargs="?", const="", default=None, metavar="REF",
                    help="change since REF (default: git merge-base HEAD main)")
    ap.add_argument("--package", default=None, metavar="ID", help="with --diff: compare against this package's est_loc")
    ap.add_argument("--projection", action="store_true", help="measured + est_loc of packages not yet merged")
    ap.add_argument("--merged", default="", help="comma-separated ids of packages already merged (with --projection)")
    ap.add_argument("--limit", type=int, default=GATE, help="cumulative gate for --projection (default 980,000)")
    # Backwards-compatible positional form used by the old `loc` target: loc.py <root> [<generated>]
    ap.add_argument("positional", nargs="*", help=argparse.SUPPRESS)
    args = ap.parse_args()

    root = args.root
    generated = args.generated
    if args.positional:
        root = root or args.positional[0]
        if len(args.positional) > 1 and not generated:
            generated = args.positional[1]
    if root is None:
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    root = os.path.abspath(root)

    if args.diff is not None:
        ref = args.diff or default_base(root)
        report = diff_report(root, ref)
        if args.package:
            est = {p[0]: p[2] for p in read_packages(root)}
            if args.package not in est:
                raise SystemExit("loc.py: unknown package %s" % args.package)
            report["package"] = args.package
            report["est_loc"] = est[args.package]
            report["limit"] = int(est[args.package] * 1.10)
            report["percent_of_estimate"] = round(100.0 * report["added"] / est[args.package], 1)
        if args.json:
            print(json.dumps(report, indent=2))
        else:
            print("loc diff against %s" % report["base"])
            for g in ("engine", "vendored", "data", "other"):
                v = report["groups"][g]
                label = g + (" (not counted)" if g in ("data", "other") else "")
                print("  %-22s +%-7d -%-7d net %+-7d in %d file(s)" % (label, v["added"], v["removed"], v["net"], v["files"]))
            print("  %-22s +%-7d -%-7d net %+-7d" % ("counted total", report["added"], report["removed"], report["net"]))
            if args.package:
                print("  package %s: added %d of est_loc %d (%.1f%%; 110%% limit %d)%s" % (
                    args.package, report["added"], report["est_loc"], report["percent_of_estimate"], report["limit"],
                    "  OVER" if report["added"] > report["limit"] else ""))
        if args.package and report["added"] > report["limit"]:
            return 1
        return 0

    m = measure(root, generated)

    if args.projection:
        packages = read_packages(root)
        merged = {x.strip() for x in args.merged.split(",") if x.strip()}
        unknown = sorted(merged - {p[0] for p in packages})
        if unknown:
            raise SystemExit("loc.py: unknown package id(s) in --merged: %s" % ", ".join(unknown))
        pending = [p for p in packages if p[0] not in merged]
        pending_est = sum(p[2] for p in pending)
        projection = m["total"] + pending_est
        result = {"measured": m["total"], "engine": m["engine"], "vendored": m["vendored"],
                  "packages": len(packages), "merged": len(packages) - len(pending),
                  "pendingEstimate": pending_est, "projection": projection, "limit": args.limit,
                  "margin": args.limit - projection}
        if args.json:
            print(json.dumps(result, indent=2))
        else:
            print("measured engine + vendored code : %9d  (engine %d, vendored code %d)" % (m["total"], m["engine"], m["vendored"]))
            print("data (not counted)          : %9d  (third_party data + tests/data)" % m["data"])
            print("packages not yet merged    : %9d  est_loc over %d of %d package(s)" % (pending_est, len(pending), len(packages)))
            print("projection                 : %9d  (gate %d, %s by %d)" % (
                projection, args.limit, "UNDER" if projection <= args.limit else "OVER", abs(args.limit - projection)))
        return 0 if projection <= args.limit else 1

    over = m["total"] >= args.budget
    if args.json:
        m["budget"] = args.budget
        m["overBudget"] = over
        print(json.dumps(m, indent=2))
    else:
        print("cpp_html line count")
        print("  engine     %9d lines in %5d files  (src, apps, tools, cmake, tests, top-level build files)" % (m["engine"], m["files"]["engine"]))
        print("  vendored   %9d lines in %5d files  (third_party source code, counted)" % (m["vendored"], m["files"]["vendored"]))
        print("  data       %9d lines in %5d files  (third_party data, tests/data; NOT counted)" % (m["data"], m["files"]["data"]))
        print("  generated  %9d lines in %5d files  (informational, not counted%s)" % (
            m["generated"], m["files"]["generated"], "" if generated else "; pass --generated DIR"))
        print("  total      %9d / %d budget (engine + vendored code)%s" % (m["total"], args.budget, "  OVER BUDGET" if over else ""))
        print("  by directory: " + ", ".join("%s %d" % kv for kv in list(m["byTopLevel"].items())[:8]))
    return 1 if over else 0


if __name__ == "__main__":
    sys.exit(main())
