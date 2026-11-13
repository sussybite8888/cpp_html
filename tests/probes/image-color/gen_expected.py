#!/usr/bin/env python3
"""Writes Chrome's decode (RGBA, color-managed to sRGB) of the color fixtures as PNGs under
tests/data/images/icc/expected/<file name with . replaced by _>.png, the references of src/codec/test/color_test.cpp.

  python3 tests/probes/image-color/gen_expected.py          (needs Chrome, see tools/chrome/chrome_ref.mjs)

Inputs: every image in tests/data/images/icc and a PngSuite subset (the gamma, chroma, 16-bit, palette, alpha and
background files, named pngsuite_<name>.png in expected/).
"""
import base64, json, os, struct, subprocess, sys, tempfile, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
ICC = os.path.join(ROOT, 'tests', 'data', 'images', 'icc')
SUITE = os.path.join(ROOT, 'tests', 'data', 'images', 'pngsuite')
PNGSUITE_SUBSET = ['basn0g08', 'basn0g16', 'basn2c16', 'basn3p08', 'basn4a16', 'basn6a08', 'basi6a16', 'bgyn6a16', 'tbbn2c16',
                   'ccwn2c08', 'ccwn3p08', 'cs3n2c16', 'cdfn2c08', 'pp0n6a08', 'tp1n3p08', 'oi4n2c16'] + \
                  [f'g{g}n{t}' for g in ('03', '04', '05', '07', '10', '25') for t in ('0g16', '2c08', '3p04')]

def chunk(t, d):
    return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)

def write_png(path, w, h, rgba):
    rows = b''.join(b'\0' + rgba[y * w * 4:(y + 1) * w * 4] for y in range(h))
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) +
                           chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))

def main():
    imgs = [(f'icc/{f}', os.path.join(ICC, f), f.replace('.', '_') + '.png') for f in sorted(os.listdir(ICC)) if f.endswith(('.png', '.jpg', '.webp'))]
    imgs += [(f'pngsuite/{n}.png', os.path.join(SUITE, n + '.png'), f'pngsuite_{n}.png') for n in PNGSUITE_SUBSET]
    tmp = tempfile.mkdtemp()
    page = os.path.join(tmp, 'decode.html')
    open(page, 'w').write('<!doctype html><body>' + ''.join(f'<img id="{i}" src="file://{p}">' for i, p, _ in imgs))
    result = os.path.join(tmp, 'out.json')
    subprocess.run(['node', os.path.join(ROOT, 'tools', 'chrome', 'chrome_ref.mjs'), page, '--probe', os.path.join(HERE, 'decode.js'),
                    '--out', result, '-o', os.path.join(tmp, 'page.png'), '--width', '640', '--height', '480'], check=True)
    data = json.load(open(result)); data = data.get('result', data)
    os.makedirs(os.path.join(ICC, 'expected'), exist_ok=True)
    for i, _, out in imgs:
        d = data[i]
        if d is None: sys.exit(f'Chrome could not decode {i}')
        write_png(os.path.join(ICC, 'expected', os.path.splitext(out)[0] + '.png'), d['w'], d['h'], base64.b64decode(d['rgba']))
    print(f'wrote {len(imgs)} references')

if __name__ == '__main__':
    main()
