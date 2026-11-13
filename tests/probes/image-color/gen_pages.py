#!/usr/bin/env python3
"""Writes the two grid pages of this probe and their cell lists (pngsuite.files.txt, icc.files.txt).

pngsuite.html: every valid PngSuite image, 16 columns of 40x40 cells, each image drawn at 32x32 (pixelated) on #808080.
icc.html:      the ICC fixtures of tests/data/images/icc, 8 columns of 72x72 cells, each image at its natural size
               (at most 64x64) at (4, 4) of its cell, pixelated, on #808080.
Compare with:  compare.mjs ours.png chrome.png pngsuite.files.txt
               compare.mjs ours.png chrome.png icc.files.txt --cols 8 --cell 72 --size 64
Render with:   html_render page.html -o ours.png --width 640 --height 480
               node tools/chrome/chrome_ref.mjs page.html -o chrome.png --width 640 --height 480
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
IMAGES = os.path.join(HERE, '..', '..', 'data', 'images')

def write(name, title, css, dirname, files, cell_class):
    cells = ''.join(f'<div class={cell_class}><img src="../../data/images/{dirname}/{f}"></div>' for f in files)
    open(os.path.join(HERE, name + '.html'), 'w').write(
        f'<!doctype html>\n<title>{title}</title>\n<style>body{{margin:0;background:#808080}}\n{css}</style>\n<div class=g>{cells}</div>\n')
    open(os.path.join(HERE, name + '.files.txt'), 'w').write('\n'.join(files) + '\n')

png = sorted(f for f in os.listdir(os.path.join(IMAGES, 'pngsuite')) if f.endswith('.png'))
write('pngsuite', 'PngSuite color management grid',
      '.g{display:grid;grid-template-columns:repeat(16,40px);grid-auto-rows:40px}\n'
      '.c{width:40px;height:40px;display:flex;align-items:center;justify-content:center}\n'
      'img{width:32px;height:32px;image-rendering:pixelated}\n', 'pngsuite', png, 'c')
icc = sorted(f for f in os.listdir(os.path.join(IMAGES, 'icc')) if f.endswith(('.png', '.jpg', '.webp')))
write('icc', 'ICC fixture grid',
      '.g{display:grid;grid-template-columns:repeat(8,72px);grid-auto-rows:72px}\n'
      '.c{position:relative;width:72px;height:72px}\n'
      'img{position:absolute;left:4px;top:4px;image-rendering:pixelated}\n', 'icc', icc, 'c')
