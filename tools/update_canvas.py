#!/usr/bin/env python3
"""Move the cpp_canvas submodule (third_party/cpp_canvas) to the newest upstream commit.

cpp_canvas is a git submodule that tracks its upstream main branch (.gitmodules: branch = main).
This tool fetches upstream, checks out the newest commit and lists what changed. With --check
it then builds the tree and runs the same checks as the merge gate: the full ctest suite and
tools/run_pages.py against the committed floors. With --commit it commits the new submodule
pointer, but only when it moved and every check passed.

  python3 tools/update_canvas.py                     # update and show the new upstream commits
  python3 tools/update_canvas.py --check --commit    # update, build, test, commit if green

exit 0: up to date, or updated and (with --check) every check passed; 1: a check failed;
2: git or the build failed.
"""

import argparse
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUB = "third_party/cpp_canvas"


def run(cmd, cwd=ROOT, capture=False):
    print("+ " + " ".join(cmd), flush=True)
    r = subprocess.run(cmd, cwd=cwd, text=True, capture_output=capture)
    if capture:
        return r.returncode, r.stdout.strip()
    return r.returncode, ""


def head():
    rc, out = run(["git", "-C", SUB, "rev-parse", "HEAD"], capture=True)
    return out if rc == 0 else None


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="build and run ctest and run_pages after updating")
    ap.add_argument("--commit", action="store_true", help="commit the new pointer when it moved and checks passed")
    ap.add_argument("--build", default="build", help="build directory for --check (default: build)")
    ap.add_argument("--jobs", default="2", help="parallel build and test jobs (default: 2)")
    args = ap.parse_args()

    if run(["git", "submodule", "update", "--init", SUB])[0] != 0:
        return 2
    before = head()
    if run(["git", "submodule", "update", "--remote", SUB])[0] != 0:
        return 2
    after = head()
    if before == after:
        print("cpp_canvas is up to date at %s" % after[:7])
    else:
        print("cpp_canvas moved %s -> %s:" % (before[:7], after[:7]))
        run(["git", "-C", SUB, "log", "--oneline", "--no-decorate", "%s..%s" % (before, after)])
        run(["git", "-C", SUB, "diff", "--stat", before, after])

    if args.check:
        build = os.path.join(ROOT, args.build)
        steps = [
            ["cmake", "-S", ".", "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
             "-DCPP_CANVAS_DIR=" + os.path.join(ROOT, SUB)],
            ["ninja", "-C", build, "-j" + args.jobs],
        ]
        for s in steps:
            if run(s)[0] != 0:
                return 2
        if run(["ctest", "--test-dir", build, "-j" + args.jobs, "--no-tests=error", "--output-on-failure", "-R", "^.+$"])[0] != 0:
            return 1
        if run([sys.executable, "tools/run_pages.py", "--render", os.path.join(build, "apps/html_render/html_render"),
                "--compare", os.path.join(build, "apps/html_compare/html_compare")])[0] != 0:
            return 1

    if args.commit and before != after:
        if not args.check:
            print("--commit needs --check: not committing an untested cpp_canvas")
            return 1
        run(["git", "add", SUB])
        if run(["git", "commit", "-m", "cpp_canvas: update to %s" % after[:7]])[0] != 0:
            return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
