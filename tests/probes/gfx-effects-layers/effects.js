// gfx-effects-layers: Chrome's pixels for blur, canvas/box/text/drop shadows, CSS filter functions, blend modes and
// Porter-Duff operators, captured from CanvasRenderingContext2D (the same Skia code paths as the CSS features).
// Shadows are drawn "alone": the shape is painted 10000px to the left and its shadow offset by 10000px.
// Samples are straight RGBA bytes packed as hex strings (compact: pretty-printed number arrays cost one line each); the C++ test compares premultiplied channels within tolerance 4.
const OFF = 10000;
function ctx2d(w, h) {
  const c = document.createElement('canvas'); c.width = w; c.height = h;
  return c.getContext('2d', { willReadFrequently: true });
}
function hex(bytes) { return Array.from(bytes, (b) => b.toString(16).padStart(2, '0')).join(''); }
// Dense alpha plane: every step-th pixel of every step-th row, run-length coded as (value, count) hex byte pairs.
// Shadow colours are uniform, so alpha carries the whole difference; step is 1 up to blur 4 (every pixel through every
// edge and corner), 2 at blur 20 and 4 at blur 60, where the field is smooth.
function rle(d, w, h, step) {
  const out = [];
  let run = -1, n = 0;
  const flush = () => { if (n) out.push(run.toString(16).padStart(2, '0') + n.toString(16).padStart(2, '0')); };
  for (let y = 0; y < h; y += step) for (let x = 0; x < w; x += step) {
    const a = d[(y * w + x) * 4 + 3];
    if (a === run && n < 255) n++; else { flush(); run = a; n = 1; }
  }
  flush();
  return out.join('');
}
const STEP = { 0: 1, 1: 1, 4: 1, 20: 2, 60: 4 };
function sample(ctx, w, h, rows, cols, B = 0) {
  const d = ctx.getImageData(0, 0, w, h).data;
  const step = STEP[B] ?? 1;
  const o = { rows: {}, cols: {}, step, dense: rle(d, w, h, step) };
  for (const y of rows) o.rows[y] = hex(d.subarray(y * w * 4, (y + 1) * w * 4));
  for (const x of cols) {
    const col = [];
    for (let y = 0; y < h; y++) col.push(d[(y * w + x) * 4], d[(y * w + x) * 4 + 1], d[(y * w + x) * 4 + 2], d[(y * w + x) * 4 + 3]);
    o.cols[x] = hex(col);
  }
  return o;
}
const S = 320, ROWS = [60, 105, 112, 160, 215], COLS = [160, 112];
const out = { size: S, rows: ROWS.join(','), cols: COLS.join(','), format: 'filters: "filter|r,g,b,a|px"; blend: "mode|back|src|px"; samples: hex RGBA' };
const BLURS = [1, 4, 20, 60];

// filter: blur(L): opaque red square on transparent.
out.blur = {};
for (const L of BLURS) {
  const c = ctx2d(S, S);
  c.filter = `blur(${L}px)`;
  c.fillStyle = 'rgb(200,40,40)';
  c.fillRect(110, 110, 100, 100);
  out.blur[L] = sample(c, S, S, ROWS, COLS, L);
}

// Shadow of a rect / rounded rect / circle; blur radius B gives sigma B/2. Shape box (110,110,100,100), offset (6,8).
function shadowOnly(B, drawShape, ox = 6, oy = 8, color = 'rgba(20,30,200,0.7)') {
  const c = ctx2d(S, S);
  c.shadowColor = color; c.shadowBlur = B; c.shadowOffsetX = OFF + ox; c.shadowOffsetY = oy;
  c.fillStyle = 'black';
  drawShape(c);
  return sample(c, S, S, ROWS, COLS, B);
}
out.rectShadow = {}; out.roundShadow = {}; out.spreadShadow = {}; out.circleShadow = {}; out.insetShadow = {};
for (const B of BLURS) {
  out.rectShadow[B] = shadowOnly(B, (c) => c.fillRect(110 - OFF, 110, 100, 100));
  out.roundShadow[B] = shadowOnly(B, (c) => { c.beginPath(); c.roundRect(110 - OFF, 110, 100, 100, 24); c.fill(); });
  // spread 8 with radius 24 -> adjusted radius 32 (r >= s: r + s)
  out.spreadShadow[B] = shadowOnly(B, (c) => { c.beginPath(); c.roundRect(102 - OFF, 102, 116, 116, 32); c.fill(); });
  out.circleShadow[B] = shadowOnly(B, (c) => { c.beginPath(); c.arc(160 - OFF, 160, 40, 0, Math.PI * 2); c.fill(); });
  // inset: clipped to the rounded box; frame = huge rect minus hole (box shrunk by spread 4, offset (6,8)).
  const c = ctx2d(S, S);
  c.beginPath(); c.roundRect(110, 110, 100, 100, 24); c.clip();
  c.shadowColor = 'rgba(20,30,200,0.7)'; c.shadowBlur = B; c.shadowOffsetX = OFF + 6; c.shadowOffsetY = 8;
  c.beginPath(); c.rect(-1000 - OFF, -1000, 4000, 4000); c.roundRect(114 - OFF, 114, 92, 92, 20); c.fill('evenodd');
  out.insetShadow[B] = sample(c, S, S, ROWS, COLS, B);
}

// The unblurred shadow shapes (blur 0): Skia's anti-aliased fill of a circle, a rounded rect and the spread rounded rect.
out.rawShadow = {
  circle: shadowOnly(0, (c) => { c.beginPath(); c.arc(160 - OFF, 160, 40, 0, Math.PI * 2); c.fill(); }),
  round: shadowOnly(0, (c) => { c.beginPath(); c.roundRect(110 - OFF, 110, 100, 100, 24); c.fill(); }),
  spread: shadowOnly(0, (c) => { c.beginPath(); c.roundRect(102 - OFF, 102, 116, 116, 32); c.fill(); }),
};

// Glyph-like outline (a capital P: lines, quads and a cubic bowl, with a counter wound the other way), as text-shadow
// draws the glyph path: blur radius B gives sigma B/2.
out.glyphShadow = {};
for (const B of BLURS) {
  out.glyphShadow[B] = shadowOnly(B, (c) => {
    c.beginPath();
    c.moveTo(120 - OFF, 100.5); c.lineTo(120 - OFF, 222.25); c.lineTo(147.5 - OFF, 222.25); c.lineTo(147.5 - OFF, 176.5);
    c.lineTo(168 - OFF, 176.5); c.bezierCurveTo(236 - OFF, 176.5, 236 - OFF, 100.5, 168 - OFF, 100.5); c.closePath();
    c.moveTo(147.5 - OFF, 124.5); c.lineTo(166 - OFF, 124.5); c.quadraticCurveTo(190 - OFF, 124.5, 190 - OFF, 139.25);
    c.quadraticCurveTo(190 - OFF, 154, 166 - OFF, 154); c.lineTo(147.5 - OFF, 154); c.closePath();
    c.fill();
  });
}

// Small blurs (sigma below 2) on 80x80 images, every pixel: Skia blurs shadow masks with its own small-sigma kernel there
// (nothing at sigma <= 1/3) and leaves filter: blur() images alone while the box window d = round(sigma * 1.88) is 1.
// Shadow shapes live in the box (14,14,40,40) offset by (2,3): rounded rects r 4 and 13, a cubic/quad blob, an ellipse at a fractional position and a concave polygon and a self-intersecting star; r 4 also
// at blur 0.6 (sigma 0.3: not blurred at all). Circles keep the 320x320 geometry of the blur probes above.
out.smallShadow = {};
const SMALL_B = [1.2, 1.5, 2, 2.5, 3, 3.5];
const SMALL_SHAPES = {
  r4: (c) => { c.beginPath(); c.roundRect(14 - OFF, 14, 40, 40, 4); c.fill(); },
  r13: (c) => { c.beginPath(); c.roundRect(14 - OFF, 14, 40, 40, 13); c.fill(); },
  ell: (c) => { c.beginPath(); c.ellipse(34.3 - OFF, 33.6, 20.2, 14.7, 0, 0, Math.PI * 2); c.fill(); },
  poly: (c) => {
    c.beginPath(); c.moveTo(14 - OFF, 20); c.lineTo(40 - OFF, 16); c.lineTo(52 - OFF, 30); c.lineTo(34 - OFF, 34);
    c.lineTo(50 - OFF, 54); c.lineTo(22 - OFF, 46); c.closePath(); c.fill();
  },
  star: (c) => {  // self-intersecting pentagram, filled non-zero
    c.beginPath();
    for (let i = 0; i < 5; i++) { const a = -Math.PI / 2 + i * 4 * Math.PI / 5; c.lineTo(34 - OFF + 22 * Math.cos(a), 36 + 22 * Math.sin(a)); }
    c.closePath(); c.fill();
  },
  blob: (c) => {
    c.beginPath(); c.moveTo(14 - OFF, 50); c.lineTo(30 - OFF, 14); c.quadraticCurveTo(54 - OFF, 14, 54 - OFF, 38);
    c.bezierCurveTo(54 - OFF, 58, 30 - OFF, 60, 14 - OFF, 50); c.closePath(); c.fill();
  },
};
for (const [name, draw] of Object.entries(SMALL_SHAPES)) for (const B of name === 'r4' || name === 'ell' || name === 'star' ? [0.6, ...SMALL_B] : SMALL_B) {
  const c = ctx2d(80, 80);
  c.shadowColor = 'rgba(20,30,200,0.7)'; c.shadowBlur = B; c.shadowOffsetX = OFF + 2; c.shadowOffsetY = 3;
  c.fillStyle = 'black';
  draw(c);
  out.smallShadow[`${name}|${B}`] = sample(c, 80, 80, [], [], B);
}
// Unblurred ellipses at integer and fractional centres and radii, to separate position from shape effects.
out.ellVar = {};
for (const [cx, cy, rx, ry, W = 80] of [[36, 36, 20, 14], [34.3, 36, 20, 20], [36, 33.6, 20, 20], [36, 36, 20.2, 14.7], [34.3, 33.6, 20.2, 14.7], [36, 36, 20, 20], [40, 40, 10, 10], [40, 40, 15, 15], [40, 40, 24, 24], [40, 40, 28, 28], [40, 40, 32, 32], [40, 40, 36, 36], [40, 40, 38, 38], [40, 40, 3.5, 3.5], [40.5, 40.25, 5, 5], [160, 160, 28, 28, 320], [160, 160, 40, 40, 320], [120, 120, 28, 28, 240], [40, 40, 28, 28, 240], [80, 80, 28, 28, 160], [60, 60, 28, 28, 120]]) {
  const c = ctx2d(W, W);
  c.shadowColor = 'rgba(20,30,200,0.7)'; c.shadowBlur = 0; c.shadowOffsetX = OFF + 2; c.shadowOffsetY = 3;
  c.fillStyle = 'black';
  c.beginPath(); c.ellipse(cx - OFF - 2, cy - 3, rx, ry, 0, 0, Math.PI * 2); c.fill();
  out.ellVar[`${cx}|${cy}|${rx}|${ry}|${W}`] = sample(c, W, W, [], [], 1);
}
out.smallCircleShadow = {};
for (const B of [1.2, 1.5, 2, 3]) out.smallCircleShadow[B] = shadowOnly(B, (c) => { c.beginPath(); c.arc(160 - OFF, 160, 40, 0, Math.PI * 2); c.fill(); });
out.smallBlur = {};
for (const L of [0.5, 0.8, 1.2, 1.5, 2.5]) {
  const c = ctx2d(80, 80);
  c.filter = `blur(${L}px)`;
  c.fillStyle = 'rgb(200,40,40)';
  c.fillRect(24, 24, 32, 32);
  out.smallBlur[L] = sample(c, 80, 80, [], [], L);
}

// filter: drop-shadow(5px 6px B colour) on a translucent green square.
out.dropShadow = {};
for (const B of BLURS) {
  const c = ctx2d(S, S);
  c.filter = `drop-shadow(5px 6px ${B}px rgba(0,0,0,0.6))`;
  c.fillStyle = 'rgba(30,160,60,0.8)';
  c.fillRect(110, 110, 100, 100);
  out.dropShadow[B] = sample(c, S, S, ROWS, COLS, B);
}

// Colour filter functions on single colours.
const COLORS = [[255,0,0,255],[0,255,0,255],[0,0,255,255],[200,120,40,255],[30,60,90,255],[255,255,255,255],[0,0,0,255],
                [128,128,128,255],[200,120,40,128],[20,200,220,200]];
const FILTERS = ['brightness(0.5)','brightness(1.7)','contrast(0.5)','contrast(1.6)','grayscale(1)','grayscale(0.4)',
                 'hue-rotate(90deg)','hue-rotate(200deg)','invert(1)','invert(0.3)','opacity(0.4)','saturate(0.3)',
                 'saturate(2.5)','sepia(1)','sepia(0.5)'];
out.filters = [];
for (const f of FILTERS) for (const col of COLORS) {
  const c = ctx2d(8, 8);
  c.filter = f; c.fillStyle = `rgba(${col[0]},${col[1]},${col[2]},${col[3] / 255})`; c.fillRect(0, 0, 8, 8);
  out.filters.push(`${f}|${col.join(',')}|${Array.from(c.getImageData(4, 4, 1, 1).data).join(',')}`);
}

// Blend modes and Porter-Duff operators: source drawn over a backdrop pixel.
const BACK = [[200,100,50,255],[30,200,120,255],[90,90,90,128],[240,240,10,255]];
const SRC = [[100,150,200,255],[250,20,60,200],[10,10,10,255],[255,255,255,128]];
const MODES = ['multiply','screen','overlay','darken','lighten','color-dodge','color-burn','hard-light','soft-light','difference',
               'exclusion','hue','saturation','color','luminosity','plus-lighter','source-over','source-in','source-out','source-atop',
               'destination-over','destination-in','destination-out','destination-atop','lighter','copy','xor'];
out.blend = [];
for (const m of MODES) for (const b of BACK) for (const s of SRC) {
  const c = ctx2d(4, 4);
  c.fillStyle = `rgba(${b[0]},${b[1]},${b[2]},${b[3] / 255})`; c.fillRect(0, 0, 4, 4);
  c.globalCompositeOperation = m;
  c.fillStyle = `rgba(${s[0]},${s[1]},${s[2]},${s[3] / 255})`; c.fillRect(0, 0, 4, 4);
  out.blend.push(`${m}|${b.join(',')}|${s.join(',')}|${Array.from(c.getImageData(2, 2, 1, 1).data).join(',')}`);
}
return out;
