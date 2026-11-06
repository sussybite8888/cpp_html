#!/usr/bin/env python3
"""Line break positions against Chrome, whatever the line boxes do (WORKPLAN layout-inline-breaking acceptance).

Reads <page>.actual.json (left by tools/run_pages.py) and <page>.ref.json for every page of an area and compares the text
offsets of each Text node's fragments, not their rectangles:
  lines      the offset ranges of the node, one per line: fragments on one line (same y in the file that holds them,
             within 1 px) merge, so a fragment split inside a line does not count: these are the line break positions
  fragments  the exact [start, end) list in logical order, as run_pages' text_rate wants them (with rectangles too)
usage: compare_offsets.py [--pages tests/pages] [--area text] [-v]
"""
import argparse
import glob
import json
import os
import sys


def text_entries(doc):
    out = {}
    for node in doc.get("nodes", []):
        for t in node.get("text", []):
            out[(node["path"], t["child"])] = t["fragments"]
    return out


def lines_of(fragments):
    lines = []
    for f in fragments:
        if lines and abs(lines[-1][0] - f[1]) <= 1:
            lines[-1][1] = min(lines[-1][1], f[4])
            lines[-1][2] = max(lines[-1][2], f[5])
        else:
            lines.append([f[1], f[4], f[5]])
    return [(a, b) for _, a, b in lines]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pages", default="tests/pages")
    ap.add_argument("--area", default="text")
    ap.add_argument("-v", action="store_true")
    args = ap.parse_args()
    line_rates, fragment_rates = [], []
    for ref_path in sorted(glob.glob(os.path.join(args.pages, args.area, "*.ref.json"))):
        name = os.path.basename(ref_path)[: -len(".ref.json")]
        actual_path = ref_path.replace(".ref.json", ".actual.json")
        if not os.path.exists(actual_path):
            line_rates.append(0.0)
            fragment_rates.append(0.0)
            print(name, "no actual")
            continue
        ref = text_entries(json.load(open(ref_path)))
        ours = text_entries(json.load(open(actual_path)))
        keys = set(ref) | set(ours)
        same_lines = same_fragments = 0
        for k in sorted(keys):
            r, o = ref.get(k), ours.get(k)
            ok_lines = r is not None and o is not None and lines_of(r) == lines_of(o)
            ok_frags = r is not None and o is not None and sorted((f[4], f[5]) for f in r) == sorted((f[4], f[5]) for f in o)
            same_lines += ok_lines
            same_fragments += ok_frags
            if args.v and not (ok_lines and ok_frags):
                print("%s %s %s\n   ours %s\n   ref  %s" % (name, k[0].replace("/html[1]/body[1]", ""), k[1],
                                                           [(f[4], f[5]) for f in o or []], [(f[4], f[5]) for f in r or []]))
        n = len(keys)
        line_rates.append(same_lines / n if n else 1.0)
        fragment_rates.append(same_fragments / n if n else 1.0)
    print("%s: pages %d, line break positions %.4f, fragment offsets %.4f" % (
        args.area, len(line_rates), sum(line_rates) / max(len(line_rates), 1), sum(fragment_rates) / max(len(fragment_rates), 1)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
