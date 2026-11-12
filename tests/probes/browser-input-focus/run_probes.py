#!/usr/bin/env python3
"""Runs the browser-input-focus event-sequence probes: for every <name>.events.json here, the page <name>.html gets the
events (chrome_ref.mjs / html_render --input) and log.js returns the event log (common.js). A probe agrees when both logs
are identical line for line (target, type, key, code, buttons, detail, button).

  python3 tests/probes/browser-input-focus/run_probes.py --html-render build-x/apps/html_render/html_render [--chrome] [--only NAME]

--chrome (re)captures <name>.chrome.json with Chrome first (only the missing ones unless --refresh). Exits 1 when fewer
than 95% of the probes agree. browser_unit runs the same comparison in-process (input_focus_test.cpp)."""
import argparse, glob, json, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
ROOT = os.path.dirname(ROOT)
MEMCAP = os.environ.get('MEMCAP', os.path.join(ROOT, '..', '_tools', 'memcap.sh'))


def main():
    p = argparse.ArgumentParser()
    p.add_argument('--html-render')
    p.add_argument('--chrome', action='store_true')
    p.add_argument('--refresh', action='store_true')
    p.add_argument('--only')
    a = p.parse_args()
    names = sorted(os.path.basename(f)[:-len('.events.json')] for f in glob.glob(os.path.join(HERE, '*.events.json')))
    if a.only:
        names = [n for n in names if n == a.only]
    log = os.path.join(HERE, 'log.js')
    agree = 0
    for n in names:
        page, events, ref = (os.path.join(HERE, n + s) for s in ('.html', '.events.json', '.chrome.json'))
        if a.chrome and (a.refresh or not os.path.exists(ref)):
            subprocess.run(['node', os.path.join(ROOT, 'tools/chrome/chrome_ref.mjs'), page, '--input', events, '--probe', log,
                            '--out', ref], check=False, timeout=180)
        if not a.html_render:
            continue
        out = os.path.join(HERE, n + '.ours.tmp')
        cmd = [a.html_render, page, '--input', events, '--probe', log, '--out', out]
        if os.path.exists(MEMCAP):
            cmd = [MEMCAP, '-m', '1024'] + cmd
        subprocess.run(cmd, check=False, timeout=180)
        try:
            with open(ref) as f: expected = json.load(f)
            with open(out) as f: got = json.load(f)
        except Exception as e:
            print(f'{n}: ERROR {e}')
            continue
        finally:
            if os.path.exists(out): os.remove(out)
        if expected == got:
            agree += 1
            print(f'{n}: ok')
        else:
            print(f'{n}: DIFFERENT')
            for i in range(max(len(expected), len(got))):
                e = expected[i] if i < len(expected) else '-'
                g = got[i] if i < len(got) else '-'
                if e != g: print(f'   {i}: chrome {e!r}\n   {i}: ours   {g!r}')
    if a.html_render:
        print(f'{agree}/{len(names)} probes agree')
        return 0 if agree * 100 >= 95 * len(names) else 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
