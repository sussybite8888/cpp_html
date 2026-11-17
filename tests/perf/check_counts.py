#!/usr/bin/env python3
"""CTest perf_load_counts: renders the synthetic load pages in tests/perf with html_render --perf-stats and checks
the style engine's work counts (never timings), so restyle and rule-index regressions show up as failures.

  check_counts.py <html_render> [page.html ...]     (default: every tests/perf/*.html with expectations below)

Each expectation is a name and a function of the stats JSON (html_render --perf-stats keys) returning
(value, bound): the check passes when value <= bound.
"""

import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def after_first(stats, per):
    """Elements restyled by the forced recalcs after the first (which styles the whole page) and the bound."""
    later = stats["forcedRecalcs"] - 1
    return stats["forcedElementsRestyled"] - stats["maxRestyledPerForced"], per * max(later, 0)


EXPECTATIONS = {
    # 2000 items, 50 class toggles each followed by offsetHeight: one element restyled per forced recalc.
    "class-toggle.html": [
        ("forced recalcs happened", lambda s: (50, s["forcedRecalcs"])),
        ("elements restyled per forced recalc after the first <= 3", lambda s: after_first(s, 3)),
    ],
    # 100 <style> elements inserted one by one: indexed in place, only the matching elements restyled.
    "many-styles.html": [
        ("sheet updates happened", lambda s: (100, s["sheetUpdates"])),
        ("rule index built from scratch at most twice", lambda s: (s["ruleSetBuilds"], 2)),
        ("rules indexed linear in the rules (no rebuild per sheet)", lambda s: (s["rulesIndexed"], 150)),
        ("elements restyled per inserted sheet <= 10", lambda s: after_first(s, 10)),
    ],
    # 3000 list items, 30 with a ::before that has content: pseudo-element styles are built for those and the
    # 3000 ::marker only (every ::before/::after matches a box-sizing rule that sets no content).
    "pseudo-few-rules.html": [
        ("pseudo-element styles built <= markers + 100", lambda s: (s["pseudoStylesBuilt"], 3100)),
        ("pseudo-element styles skipped without a cascade", lambda s: (5000, s["pseudoSkipped"])),
    ],
    # 1000 rows in a web font that loads after the first layout: refreshed without a second cascade.
    "web-font.html": [
        ("styles refreshed for the font load", lambda s: (1900, s["fontRefreshes"])),
        ("elements restyled: the first style only", lambda s: (s["elementsRestyled"], 2100)),
    ],
    # 200 shadow roots sharing one adopted sheet, then 20 get a <style> of their own one by one.
    "shadow-styles.html": [
        ("rule sets built: shared one + one per own <style> + document", lambda s: (s["ruleSetBuilds"], 25)),
        ("rules indexed", lambda s: (s["rulesIndexed"], 200)),
        ("elements restyled per shadow tree sheet change <= 10", lambda s: after_first(s, 10)),
    ],
}


def run(render, page, out):
    cmd = [render, page, "--perf-stats", out, "--deterministic", "--log-level", "error", "--timeout", "30"]
    proc = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, timeout=120)
    if proc.returncode != 0:
        return None, "html_render exited %d: %s" % (proc.returncode, proc.stderr[-500:])
    with open(out) as f:
        return json.load(f), None


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    render = sys.argv[1]
    pages = sys.argv[2:] or sorted(EXPECTATIONS)
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name in pages:
            page = name if os.path.isabs(name) else os.path.join(HERE, name)
            stats, error = run(render, page, os.path.join(tmp, "stats.json"))
            if stats is None:
                print("FAIL %s: %s" % (name, error))
                failures += 1
                continue
            for label, check in EXPECTATIONS.get(os.path.basename(page), []):
                value, bound = check(stats)
                ok = value <= bound
                failures += not ok
                print("%s %s: %s (%d <= %d)" % ("PASS" if ok else "FAIL", os.path.basename(page), label, value, bound))
    print("perf_load_counts: %d failure(s)" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
