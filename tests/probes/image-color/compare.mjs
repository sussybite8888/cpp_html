#!/usr/bin/env node
// Per-cell comparison of two screenshots of a grid page (tests/probes/image-color/*.html).
//   node compare.mjs ours.png chrome.png names.txt [--cols 16] [--cell 40] [--size 32] [--mean 2] [--max 12] [--strict N] [--detail N]
// Each cell is `cell` x `cell` pixels; the central `size` x `size` area is compared on R, G and B. A cell passes when
// its mean channel difference is <= --mean and its max difference is <= --max. Prints every failing cell and exits
// non-zero when more than --strict cells (default 0) fail. --detail N also prints the N worst pixels of each failing cell.
import fs from 'node:fs';
import zlib from 'node:zlib';

function decode(path) {
  const b = fs.readFileSync(path);
  let o = 8, w, h, ct, bd; const idat = [];
  while (o < b.length) {
    const len = b.readUInt32BE(o), t = b.toString('ascii', o + 4, o + 8), d = b.subarray(o + 8, o + 8 + len);
    if (t === 'IHDR') { w = d.readUInt32BE(0); h = d.readUInt32BE(4); bd = d[8]; ct = d[9]; }
    else if (t === 'IDAT') idat.push(d);
    o += 12 + len;
  }
  if (bd !== 8 || (ct !== 2 && ct !== 6)) throw new Error(`${path}: expected 8-bit RGB(A), got depth ${bd} type ${ct}`);
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const bpp = ct === 6 ? 4 : 3, stride = w * bpp, out = Buffer.alloc(w * h * 4);
  let prev = Buffer.alloc(stride), p = 0;
  for (let y = 0; y < h; y++) {
    const f = raw[p++], line = Buffer.from(raw.subarray(p, p + stride)); p += stride;
    for (let x = 0; x < stride; x++) {
      const a = x >= bpp ? line[x - bpp] : 0, up = prev[x], c = x >= bpp ? prev[x - bpp] : 0;
      let v = line[x];
      if (f === 1) v += a; else if (f === 2) v += up; else if (f === 3) v += (a + up) >> 1;
      else if (f === 4) { const pp = a + up - c, pa = Math.abs(pp - a), pb = Math.abs(pp - up), pc = Math.abs(pp - c); v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? up : c); }
      line[x] = v & 255;
    }
    for (let x = 0; x < w; x++) { const i = (y * w + x) * 4; for (let c = 0; c < 3; c++) out[i + c] = line[x * bpp + c]; out[i + 3] = 255; }
    prev = line;
  }
  return { w, h, px: out };
}

const args = process.argv.slice(2);
const opt = { cols: 16, cell: 40, size: 32, mean: 2, max: 12, strict: 0, detail: 0 };
const pos = [];
for (let i = 0; i < args.length; i++) {
  if (args[i].startsWith('--')) opt[args[i].slice(2)] = Number(args[++i]); else pos.push(args[i]);
}
const [aPath, bPath, listPath] = pos;
const A = decode(aPath), B = decode(bPath);
const names = fs.readFileSync(listPath, 'utf8').split('\n').filter(Boolean);
const inset = (opt.cell - opt.size) >> 1;
const bad = [];
let worstMean = 0, worstMax = 0;
names.forEach((name, i) => {
  const cx = (i % opt.cols) * opt.cell + inset, cy = Math.floor(i / opt.cols) * opt.cell + inset;
  let sum = 0, max = 0;
  for (let y = cy; y < cy + opt.size; y++) for (let x = cx; x < cx + opt.size; x++) {
    const k = (y * A.w + x) * 4;
    for (let c = 0; c < 3; c++) { const d = Math.abs(A.px[k + c] - B.px[k + c]); sum += d; if (d > max) max = d; }
  }
  const mean = sum / (opt.size * opt.size * 3);
  worstMean = Math.max(worstMean, mean); worstMax = Math.max(worstMax, max);
  if (mean > opt.mean || max > opt.max) {
    bad.push(`${name} mean=${mean.toFixed(2)} max=${max}`);
    if (opt.detail) {
      const px = [];
      for (let y = cy; y < cy + opt.size; y++) for (let x = cx; x < cx + opt.size; x++) {
        const k = (y * A.w + x) * 4;
        px.push([Math.max(...[0, 1, 2].map((c) => Math.abs(A.px[k + c] - B.px[k + c]))), x - cx, y - cy, [...A.px.subarray(k, k + 3)], [...B.px.subarray(k, k + 3)]]);
      }
      px.sort((p, q) => q[0] - p[0]);
      for (const p of px.slice(0, opt.detail)) bad.push(`    (${p[1]},${p[2]}) ours ${p[3]} chrome ${p[4]}`);
    }
  }
});
console.log(`${bad.length} of ${names.length} cells miss (mean<=${opt.mean}, max<=${opt.max}); worst mean ${worstMean.toFixed(2)}, worst max ${worstMax}`);
if (bad.length) console.log(bad.join('\n'));
process.exit(bad.length > opt.strict ? 1 : 0);
