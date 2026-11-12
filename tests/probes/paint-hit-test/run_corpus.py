#!/usr/bin/env python3
"""Runs center.js on corpus pages with Chrome (cached in chrome/) and html_render and compares what elementFromPoint finds.

  python3 tests/probes/paint-hit-test/run_corpus.py --html-render build-x/apps/html_render/html_render [--area text] [--glob 'flex-*'] [--jobs 2]

A probe agrees when both engines found the same element (by path) at the centre of the same node, whatever the centre is in
each engine: a probe Chrome ran and html_render did not (a node html_render lacks or hides) counts as a disagreement. The probes
whose centres differ by more than 1 px between the engines (a layout difference, not a hit-test one) are also counted apart, and
the second figure leaves them out."""
import argparse, concurrent.futures, glob, json, os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PROBE = os.path.join(ROOT, 'tests/probes/paint-hit-test/center.js')
CACHE = os.path.join(ROOT, 'tests/probes/paint-hit-test/chrome')
FIELDS = ('hit',)
MEMCAP = os.environ.get('MEMCAP', os.path.join(ROOT, '..', '_tools', 'memcap.sh'))


def run(cmd):
    return subprocess.run(cmd, capture_output=True, timeout=120).returncode


def one(page, html_render):
    name = os.path.relpath(page, os.path.join(ROOT, 'tests/pages')).replace('/', '__')[:-5]
    ref, out = os.path.join(CACHE, name + '.json'), os.path.join(CACHE, name + '.ours.tmp')
    try:
        if not os.path.exists(ref):
            run(['node', os.path.join(ROOT, 'tools/chrome/chrome_ref.mjs'), page, '--probe', PROBE, '--out', ref])
            if os.path.exists(ref):
                with open(ref) as f: data = json.load(f)
                with open(ref, 'w') as f: json.dump(data, f, separators=(',', ':'))
        run([MEMCAP, '-m', '1024', html_render, page, '--probe', PROBE, '--out', out])
        with open(ref) as f: expected = {r['node']: r for r in json.load(f)}
        with open(out) as f: got = json.load(f)
    except Exception as e:
        return name, None, str(e)
    finally:
        if os.path.exists(out): os.remove(out)
    agree = apart = movedAgree = 0
    bad = []
    for r in got:
        e = expected.get(r['node'])
        if not e: continue
        moved = abs(e['x'] - r['x']) > 1 or abs(e['y'] - r['y']) > 1
        apart += moved
        differing = [f for f in FIELDS if e.get(f) != r.get(f)]
        if not differing:
            agree += 1
            movedAgree += moved
        else: bad.append((r['node'], [(f, e.get(f), r.get(f)) for f in differing], 'moved' if moved else ''))
    return name, (agree, len(expected), apart, movedAgree, bad), None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--html-render', required=True)
    ap.add_argument('--area', default='*')
    ap.add_argument('--glob', default='*')
    ap.add_argument('--jobs', type=int, default=2)
    ap.add_argument('--verbose', action='store_true')
    ap.add_argument('--probe', choices=('center', 'grid'), default='center', help='center.js (the acceptance probe) or grid.js (lists and caret positions too)')
    a = ap.parse_args()
    global PROBE, CACHE, FIELDS
    PROBE = os.path.join(ROOT, 'tests/probes/paint-hit-test', a.probe + '.js')
    CACHE = os.path.join(ROOT, 'tests/probes/paint-hit-test', 'chrome' if a.probe == 'center' else 'chrome_grid')
    FIELDS = ('hit',) if a.probe == 'center' else ('hit', 'list', 'caret')
    os.makedirs(CACHE, exist_ok=True)
    pages = sorted(glob.glob(os.path.join(ROOT, 'tests/pages', a.area, a.glob + '.html')))
    totals = [0, 0, 0, 0]
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        for name, res, err in pool.map(lambda p: one(p, a.html_render), pages):
            if res is None:
                print('%-40s ERROR %s' % (name, err))
                continue
            agree, expected, apart, movedAgree, bad = res
            for i, v in enumerate((agree, expected, apart, movedAgree)): totals[i] += v
            if bad or a.verbose:
                print('%-40s %d/%d agree, %d moved' % (name, agree, expected, apart))
                for b in bad[:6]: print('    ', b)
    agree, expected, apart, movedAgree = totals
    print('TOTAL agree %d of %d Chrome probes (%.4f); %d probes moved by layout, %d of those agree; leaving the moved ones out: %d of %d (%.4f)' % (
        agree, expected, agree / max(1, expected), apart, movedAgree, agree - movedAgree, expected - apart,
        (agree - movedAgree) / max(1, expected - apart)))


main()
