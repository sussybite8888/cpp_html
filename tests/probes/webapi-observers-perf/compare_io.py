#!/usr/bin/env python3
"""Compares two io.js probe results (Chrome's and ours): the share of IntersectionObserver entries that agree within 1 px
(rects), 0.01 (ratio) and exactly (isIntersecting). usage: compare_io.py chrome.json ours.json [--list]"""
import json
import sys


def close(a, b, tol):
    if a is None or b is None:
        return a is b or (a is None and b is None)
    return all(abs(x - y) <= tol for x, y in zip(a, b)) and len(a) == len(b)


def main():
    chrome = json.load(open(sys.argv[1]))
    ours = json.load(open(sys.argv[2]))
    total = agree = 0
    for stage, observers in chrome.items():
        for label, entries in observers.items():
            mine = ours.get(stage, {}).get(label, {})
            for ident, c in entries.items():
                total += 1
                o = mine.get(ident)
                ok = (o is not None and c["i"] == o["i"] and abs(c["r"] - o["r"]) <= 0.01 and close(c["b"], o["b"], 1)
                      and close(c["x"], o["x"], 1) and close(c["root"], o["root"], 1))
                agree += ok
                if not ok and "--list" in sys.argv:
                    print(stage, label, ident, "chrome", c, "ours", o)
            for ident in mine:
                if ident not in entries:
                    total += 1
                    if "--list" in sys.argv:
                        print(stage, label, ident, "only in ours", mine[ident])
    print("agree %d of %d entries (%.1f%%)" % (agree, total, 100.0 * agree / max(total, 1)))
    return 0 if total and agree / total >= 0.98 else 1


sys.exit(main())
