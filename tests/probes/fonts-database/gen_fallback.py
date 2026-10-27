#!/usr/bin/env python3
"""Measures Chrome's system-font fallback, one code point per element, through chrome_ref.mjs --fonts.

  gen_fallback.py sweep --out raw.json [--base Helvetica] [--weight 400] [--style normal] [--lang en] [--stride 1]
                        [--lo 0] [--hi 0x3FFFF] [--chunk 8000]
  gen_fallback.py runs  raw.json [raw2.json ...] > runs.json     (run-length encode; baseline first)

Each assigned code point (UnicodeData.txt of third_party/unicode, minus Cc/Cs/Co) gets its own <div> whose font is
`<base>` (the base is the font Blink's fallback starts from: CTFontCreateForString is relative to it). The font
Chrome reports for the div (CSS.getPlatformFontsForNode, postScriptName of the largest glyph count) is the answer;
when the base font itself covers the code point the answer is the base's PostScript name.

The output of `runs` is what src/fonts/mac/chrome_fallback.json is built from by `build` below.
"""
import argparse, collections, json, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
CHROME_REF = os.path.join(ROOT, 'tools', 'chrome', 'chrome_ref.mjs')


def assigned_codepoints(lo, hi):
    out = []
    first = None
    with open(os.path.join(ROOT, 'third_party', 'unicode', 'UnicodeData.txt'), encoding='utf-8') as f:
        for line in f:
            p = line.split(';')
            if len(p) < 3:
                continue
            cp = int(p[0], 16)
            name, gc = p[1], p[2]
            if name.endswith(', First>'):
                first = cp
                continue
            start = first if (name.endswith(', Last>') and first is not None) else cp
            first = None
            if gc in ('Cc', 'Cs', 'Co', 'Cn'):
                continue
            for c in range(start, cp + 1):
                if lo <= c <= hi:
                    out.append(c)
    return out


def run_chrome(html_path, json_path):
    cmd = ['/Users/darren/cpp_html-wt/_tools/memcap.sh', '-m', '3500', '-t', '500', 'node', CHROME_REF, html_path,
           '--layout', json_path, '--fonts', '--no-style']
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def sweep(a):
    cps = assigned_codepoints(a.lo, a.hi)
    if a.stride > 1:
        cps = [c for i, c in enumerate(cps) if i % a.stride == 0]
    result = {}
    tmp = tempfile.mkdtemp(prefix='fbsweep')
    for i in range(0, len(cps), a.chunk):
        part = cps[i:i + a.chunk]
        hp, jp = os.path.join(tmp, 'p.html'), os.path.join(tmp, 'p.json')
        with open(hp, 'w', encoding='utf-8') as f:
            f.write('<!doctype html><meta charset=utf-8><html lang="%s"><body style="margin:0;white-space:pre;'
                    'font:%s %s 16px %s">' % (a.lang, a.style, a.weight, a.base))
            for c in part:
                f.write('<div>&#%d;</div>' % c)
        run_chrome(hp, jp)
        d = json.load(open(jp))
        divs = [n for n in d['nodes'] if n['tag'] == 'div']
        assert len(divs) == len(part), (len(divs), len(part))
        for c, n in zip(part, divs):
            fonts = n.get('fonts') or []
            if fonts:
                best = max(fonts, key=lambda x: x['glyphs'])
                result[c] = best['postScriptName']
            else:
                result[c] = None
        print('swept', i + len(part), '/', len(cps), file=sys.stderr)
    json.dump({'base': a.base, 'weight': a.weight, 'style': a.style, 'lang': a.lang, 'stride': a.stride,
               'cps': {str(k): v for k, v in result.items()}}, open(a.out, 'w'))


def to_runs(raw):
    cps = sorted(int(k) for k in raw['cps'])
    runs = []
    for c in cps:
        ps = raw['cps'][str(c)]
        if runs and runs[-1][2] == ps and runs[-1][1] + (raw['stride'] if raw['stride'] > 1 else 1) >= c:
            runs[-1][1] = c
        elif runs and runs[-1][2] == ps and raw['stride'] == 1 and runs[-1][1] + 1 == c:
            runs[-1][1] = c
        else:
            runs.append([c, c, ps])
    return runs


# --- building src/fonts/mac/chrome_fallback.json ---------------------------------------------------------------------

def load_members():
    """NSFontManager members per family (src/fonts/mac/appkit_members.tsv): [(ps, appKitWeight, traits)] in order."""
    fam_of, members = {}, {}
    for line in open(os.path.join(ROOT, 'src', 'fonts', 'mac', 'appkit_members.tsv'), encoding='utf-8'):
        fam, ps, style, w, tr = line.rstrip('\n').split('\t')
        fam_of[ps] = fam
        members.setdefault(fam, []).append((ps, int(w), int(tr)))
    return fam_of, members


ANCHORS = [(100, 2), (200, 3), (300, 4), (400, 5), (500, 6), (600, 8), (700, 9), (800, 10), (900, 12)]


def app_kit_target(w):
    if w <= 100:
        return 2.0
    if w >= 900:
        return 12.0
    for (a, x), (b, y) in zip(ANCHORS, ANCHORS[1:]):
        if a <= w <= b:
            return x + (y - x) * (w - a) / (b - a)


def predict(fam_of, members, ps, weight, italic):
    """The face FontDatabase::matchStyle picks in ps's family (same algorithm as src/fonts/font_database.cpp)."""
    fam = fam_of.get(ps)
    if not fam:
        return ps
    t = app_kit_target(weight)
    best, key = None, None
    for idx, (p, aw, tr) in enumerate(members[fam]):
        d = aw - t
        bold_pen = 1 if (5 < t < 6 and tr & 2) else 0
        if t <= 5:
            direction = 0 if d <= 0 else 1
        elif t <= 6:
            direction = 0 if (d >= 0 and aw <= 6) else (1 if d < 0 else 2)
        else:
            direction = 0 if d >= 0 else 1
        k = (bool(tr & 1) != italic, (1 if tr & 0x40 else 0) + bold_pen, direction, abs(d), idx)
        if key is None or k < key:
            best, key = p, k
    return best


def runs_from(cps_map, stride):
    """Merges samples into [lo, hi, ps] runs. A sweep with stride N samples every Nth code point, so each sample stands
    for its neighbourhood of N code points (c - (N-1)//2 .. c + N//2); neighbouring samples with the same answer merge."""
    runs = []
    before, after = (stride - 1) // 2, stride // 2
    for c in sorted(cps_map):
        ps = cps_map[c]
        lo, hi = max(0, c - before), c + after
        if runs and runs[-1][2] == ps and lo <= runs[-1][1] + 1:
            runs[-1][1] = max(runs[-1][1], hi)
        else:
            if runs and lo <= runs[-1][1]:
                lo = runs[-1][1] + 1
            runs.append([lo, hi, ps])
    return runs


def build(a):
    fam_of, members = load_members()
    raw = lambda name: json.load(open(os.path.join(a.raw_dir, name)))['cps']
    base = {int(k): v for k, v in raw(a.base).items()}
    lines = []
    emit = lambda lo, hi, ps, **kw: lines.append(dict([('lo', lo), ('hi', hi), ('ps', ps)] + list(kw.items())))
    # Default entries: what Chrome renders for a code point the base font lacks. Code points the Helvetica base covers
    # (answer "Helvetica") and unrendered ones (None) carry no fallback information.
    info = {c: v for c, v in base.items() if v not in (None, 'Helvetica')}
    for lo, hi, ps in runs_from(info, 1):
        emit(lo, hi, ps)
    # Weight/style variations: store only what family-level matching of the default entry does not predict. A sweep
    # samples every `stride`-th code point, so an exception holds for a whole default run when every sample inside the
    # run agrees on it, and otherwise only around the samples that differ.
    default_runs = runs_from(info, 1)
    run_of = {}
    for idx, (lo, hi, ps) in enumerate(default_runs):
        for c in range(lo, hi + 1):
            run_of[c] = idx
    for name in sorted(os.listdir(a.raw_dir)):
        if not name.startswith('v_w'):
            continue
        meta = json.load(open(os.path.join(a.raw_dir, name)))
        weight, italic = int(meta['weight']), meta['style'] != 'normal'
        seen = {}
        for k, v in meta['cps'].items():
            c = int(k)
            if c in run_of and v is not None:
                seen.setdefault(run_of[c], []).append((c, v))
        diffs = {}
        for idx, samples in seen.items():
            lo, hi, b0 = default_runs[idx]
            if b0 == 'Helvetica':
                continue
            predicted = predict(fam_of, members, b0, weight, italic)
            values = {v for _, v in samples}
            if len(values) == 1 and next(iter(values)) not in (predicted, 'Helvetica'):
                emit(lo, hi, next(iter(values)), w=weight, s=1 if italic else 0)
                continue
            for c, v in samples:
                if v not in (predicted, 'Helvetica'):
                    diffs[c] = v
        for lo, hi, ps in runs_from(diffs, meta['stride']):
            emit(lo, hi, ps, w=weight, s=1 if italic else 0)
    # Locale entries: where the language changes the answer.
    for name in sorted(os.listdir(a.raw_dir)):
        if not name.startswith('l_'):
            continue
        meta = json.load(open(os.path.join(a.raw_dir, name)))
        loc = meta['lang']
        diffs = {}
        for k, v in meta['cps'].items():
            c = int(k)
            if v in (None, 'Helvetica'):
                continue
            if info.get(c) != v:
                diffs[c] = v
        for lo, hi, ps in runs_from(diffs, meta['stride']):
            emit(lo, hi, ps, l=loc)
    # Base-class entries (serif = Times, mono = Menlo, ui = system-ui): differences from the default answer. Files are
    # named b_<class>_<part>.json; the base's own PostScript name (what it reports for A-Z) carries no information.
    by_class = {}
    for name in sorted(os.listdir(a.raw_dir)):
        if name.startswith('b_'):
            by_class.setdefault(name.split('_')[1], []).append(name)
    for cls, names in by_class.items():
        cps_all, stride = {}, 1
        for name in names:
            meta = json.load(open(os.path.join(a.raw_dir, name)))
            for k, v in meta['cps'].items():
                cps_all[int(k)] = v
            stride = max(stride, meta['stride'])
        letters = collections.Counter(cps_all.get(c) for c in range(0x41, 0x5B))
        base_ps = letters.most_common(1)[0][0]
        diffs = {}
        for c, v in cps_all.items():
            if v is None or (v == base_ps and c < 0x80):
                continue
            if info.get(c) != v:
                diffs[c] = v
        for lo, hi, ps in runs_from(diffs, stride):
            emit(lo, hi, ps, b=cls)
    # One entry per (PostScript name, locale class, base class, weight, style) listing its code point ranges.
    groups = collections.OrderedDict()
    for e in sorted(lines, key=lambda e: (e.get('l', ''), e.get('b', ''), e.get('w', 0), e.get('s', -1), e['ps'], e['lo'])):
        key = tuple((k, e[k]) for k in ('ps', 'l', 'b', 'w', 's') if k in e)
        groups.setdefault(key, []).append([e['lo'], e['hi']])
    with open(a.out, 'w', encoding='utf-8') as f:
        f.write('[\n')
        items = list(groups.items())
        for i, (key, ranges) in enumerate(items):
            entry = dict(key)
            entry['r'] = ranges
            f.write(json.dumps(entry, ensure_ascii=False, separators=(',', ':')) + (',\n' if i + 1 < len(items) else '\n'))
        f.write(']\n')
    print(len(lines), 'runs in', len(groups), 'entries', file=sys.stderr)


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest='cmd')
    s = sub.add_parser('sweep')
    s.add_argument('--out', required=True)
    s.add_argument('--base', default='Helvetica')
    s.add_argument('--weight', default='400')
    s.add_argument('--style', default='normal')
    s.add_argument('--lang', default='en')
    s.add_argument('--stride', type=int, default=1)
    s.add_argument('--lo', type=lambda x: int(x, 0), default=0)
    s.add_argument('--hi', type=lambda x: int(x, 0), default=0xE01FF)
    s.add_argument('--chunk', type=int, default=8000)
    r = sub.add_parser('runs')
    r.add_argument('raw', nargs='+')
    b = sub.add_parser('build')
    b.add_argument('--raw-dir', required=True)
    b.add_argument('--base', default='base_Helvetica_400_normal_en.json')
    b.add_argument('--out', default=os.path.join(ROOT, 'src', 'fonts', 'mac', 'chrome_fallback.json'))
    a = ap.parse_args()
    if a.cmd == 'sweep':
        sweep(a)
    elif a.cmd == 'build':
        build(a)
    elif a.cmd == 'runs':
        for p in a.raw:
            raw = json.load(open(p))
            print(json.dumps({'meta': {k: raw[k] for k in ('base', 'weight', 'style', 'lang', 'stride')},
                              'runs': to_runs(raw)}))
    else:
        ap.print_help()


if __name__ == '__main__':
    main()
