// canvas2d: behaviour the review asked about, as Chrome on macOS does it (arcs, drawImage with negative sizes,
// putImageData and the clip, alpha:false compositing, degenerate gradients and strokes, singular transforms, hit tests on
// edges, ImageData over a caller's array, transfer, color spaces, color glyphs, maxWidth, detached buffers).
// Captured with Chrome 159.0.8154.113.
const out = {};
const mk = (w, h, o) => { const c = document.createElement('canvas'); c.width = w; c.height = h; return c.getContext('2d', o); };
const px = (c, x, y) => Array.from(c.getImageData(x, y, 1, 1).data).join();
const run = async (name, f) => { try { out[name] = await f(); } catch (e) { out[name] = 'throws ' + e.name; } };

await run('arc', () => {
  const r = [];
  const cases = [[0, 2 * Math.PI, false], [0, 2 * Math.PI, true], [2 * Math.PI, 0, false], [2 * Math.PI, 0, true],
    [-Math.PI / 2, Math.PI * 1.5, true], [-Math.PI / 2, Math.PI * 1.5, false], [0, 0, true], [0, 0, false],
    [1, 1 + 4 * Math.PI, true], [Math.PI / 2, -Math.PI, true], [-3 * Math.PI / 2, -Math.PI, true],
    [(512 + 1 / 2) * Math.PI, (1024 - 1) * Math.PI, true], [(1024 - 1) * Math.PI, (512 + 1 / 2) * Math.PI, false],
    [(1024 - 1) * Math.PI, (512 + 1 / 2) * Math.PI, true], [0, 2 * Math.PI - 1e-4, true], [0, 2 * Math.PI + 1e-4, false],
    [0, Math.PI / 2, true], [0, -Math.PI / 2, false]];
  for (const [a, b, ccw] of cases) {
    const c = mk(40, 40);
    c.beginPath(); c.moveTo(20, 20); c.arc(20, 20, 15, a, b, ccw); c.fill();
    const e = mk(40, 40);
    e.beginPath(); e.moveTo(20, 20); e.ellipse(20, 20, 15, 10, 0, a, b, ccw); e.fill();
    const at = (g, rx, ry) => [[1, 1], [-1, 1], [-1, -1], [1, -1]].map(([sx, sy]) => g.getImageData(20 + sx * rx - (sx < 0), 20 + sy * ry - (sy < 0), 1, 1).data[3] > 127 ? 1 : 0).join('');
    r.push(at(c, 6, 6) + '/' + at(e, 6, 4));
  }
  const c = mk(40, 40);
  c.beginPath(); c.arc(20, 20, 15, 0, 2 * Math.PI, false); c.arc(20, 20, 8, 0, 2 * Math.PI, true); c.fill();
  r.push('annulus ' + px(c, 20, 20) + ' ' + px(c, 20, 8));
  return r;
});

await run('negativeDrawImage', () => {
  const s = mk(20, 10);
  s.fillStyle = '#f00'; s.fillRect(0, 0, 10, 10); s.fillStyle = '#00f'; s.fillRect(10, 0, 10, 10);
  const r = [];
  for (const args of [[40, 40, -40, -40], [0, 0, 40, 40], [20, 0, -20, 10, 0, 0, 40, 40], [0, 0, 20, 10, 40, 40, -40, -40], [20, 10, -20, -10, 40, 40, -40, -40], [10, 0, -10, 10, 0, 0, 40, 40]]) {
    const c = mk(40, 40);
    c.drawImage(s.canvas, ...args);
    r.push(px(c, 8, 20) + ' | ' + px(c, 32, 20));
  }
  return r;
});

await run('putClip', () => {
  const r = [];
  for (const size of [5, 0]) {
    const c = mk(20, 20);
    c.beginPath(); c.rect(0, 0, size, size); c.clip();
    const d = c.createImageData(10, 10);
    for (let i = 0; i < d.data.length; i += 4) { d.data[i] = 255; d.data[i + 3] = 128; }
    c.putImageData(d, 4, 4);
    r.push(px(c, 4, 4) + ' ' + px(c, 12, 12));
  }
  return r;
});

await run('opaque', () => {
  const r = [];
  for (const op of ['source-over', 'destination-out', 'destination-in', 'source-in', 'source-out', 'destination-atop', 'xor', 'copy', 'destination-over', 'source-atop', 'multiply', 'lighter']) {
    const c = mk(10, 10, { alpha: false });
    c.fillStyle = '#c86432'; c.fillRect(0, 0, 10, 10);
    c.globalCompositeOperation = op;
    c.fillStyle = 'rgba(0, 0, 255, 0.5)'; c.fillRect(0, 0, 5, 10);
    r.push(op + ' ' + px(c, 2, 2) + ' ' + px(c, 7, 2));
  }
  const c = mk(10, 10, { alpha: false });
  c.fillStyle = '#fff'; c.fillRect(0, 0, 10, 10);
  const s = mk(5, 10); s.fillStyle = 'rgba(0, 255, 0, 0.5)'; s.fillRect(0, 0, 5, 10);
  c.globalCompositeOperation = 'copy'; c.drawImage(s.canvas, 0, 0);
  r.push('image-copy ' + px(c, 2, 2) + ' ' + px(c, 7, 2));
  return r;
});

await run('zeroGradient', () => {
  const r = [];
  for (const f of ['fillRect', 'fill', 'stroke', 'strokeRect', 'fillText', 'strokeText']) {
    const c = mk(40, 40);
    const g = c.createLinearGradient(5, 5, 5, 5);
    g.addColorStop(0, '#f00'); g.addColorStop(1, '#00f');
    c.fillStyle = g; c.strokeStyle = g; c.lineWidth = 6; c.font = '30px Helvetica';
    if (f === 'fillRect') c.fillRect(0, 0, 40, 40);
    else if (f === 'strokeRect') c.strokeRect(5, 5, 30, 30);
    else if (f === 'fillText' || f === 'strokeText') c[f]('WW', 0, 30);
    else { c.beginPath(); c.rect(5, 5, 30, 30); c[f](); }
    r.push(f + ' ' + c.getImageData(0, 0, 40, 40).data.reduce((a, v) => a + v, 0));
  }
  return r;
});

await run('singular', () => {
  const r = [];
  const fillAt = (body) => { const c = mk(30, 30); body(c); return px(c, 6, 6) + ' ' + px(c, 20, 20); };
  r.push(fillAt((c) => { c.beginPath(); c.rect(2, 2, 10, 10); c.scale(0, 0); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }));
  r.push(fillAt((c) => { c.beginPath(); c.rect(2, 2, 10, 10); c.save(); c.scale(1, 0); c.restore(); c.fill(); }));
  r.push(fillAt((c) => { c.beginPath(); c.rect(2, 2, 10, 10); c.scale(0, 0); c.resetTransform(); c.fill(); }));
  r.push(fillAt((c) => { c.translate(10, 10); c.beginPath(); c.rect(-8, -8, 10, 10); c.scale(0, 1); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }));
  r.push(fillAt((c) => { c.beginPath(); c.rect(2, 2, 10, 10); c.scale(1, 0); c.rect(15, 15, 10, 10); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }));
  r.push(fillAt((c) => { c.beginPath(); c.scale(1, 0); c.arc(20, 20, 8, 0, 7); c.setTransform(1, 0, 0, 1, 0, 0); c.fill(); }));
  r.push(fillAt((c) => { c.beginPath(); c.scale(0, 0); c.moveTo(2, 2); c.lineTo(28, 2); c.lineTo(28, 28); c.setTransform(1, 0, 0, 1, 0, 0); c.lineTo(2, 28); c.fill(); }));
  r.push(fillAt((c) => { c.beginPath(); c.moveTo(2, 2); c.lineTo(12, 2); c.scale(0, 0); c.lineTo(28, 28); c.setTransform(1, 0, 0, 1, 0, 0); c.lineTo(12, 12); c.lineTo(2, 12); c.fill(); }));
  return r;
});

await run('prune', () => {
  const r = [];
  const count = (body) => {
    const c = mk(40, 40);
    c.lineWidth = 10; c.strokeStyle = '#000';
    body(c);
    const d = c.getImageData(0, 0, 40, 40).data;
    let n = 0;
    for (let i = 3; i < d.length; i += 4) if (d[i] > 127) n++;
    return n;
  };
  for (const cap of ['round', 'square']) {
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.moveTo(20, 20); c.lineTo(20, 20); c.stroke(); }));
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.moveTo(20, 20); c.lineTo(20, 20); c.closePath(); c.stroke(); }));
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.rect(20, 20, 0, 0); c.stroke(); }));
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.moveTo(20, 20); c.stroke(); }));
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.moveTo(20, 20); c.quadraticCurveTo(20, 20, 20, 20); c.stroke(); }));
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.arc(20, 20, 0, 0, 7); c.stroke(); }));
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.moveTo(10, 20); c.lineTo(10, 20); c.lineTo(30, 20); c.stroke(); }));
    r.push(count((c) => { c.lineCap = cap; c.beginPath(); c.moveTo(10, 20); c.lineTo(30, 20); c.moveTo(10, 5); c.lineTo(10, 5); c.stroke(); }));
  }
  for (const join of ['miter', 'round', 'bevel']) {
    r.push(join + ' ' + count((c) => { c.lineJoin = join; c.strokeRect(10, 20, 20, 0); }));
    r.push(join + ' ' + count((c) => { c.lineJoin = join; c.strokeRect(20, 10, 0, 20); }));
  }
  r.push(count((c) => { c.lineCap = 'round'; c.strokeRect(20, 20, 0, 0); }));
  return r;
});

await run('edges', () => {
  const c = mk(100, 100);
  c.rect(20, 0, 20, 20);
  const r = [[20, 0], [40, 0], [20, 20], [40, 20], [30, 0], [30, 20], [20, 10], [40, 10], [40.01, 10], [30, 20.01], [19.99, 10]].map(([x, y]) => c.isPointInPath(x, y));
  c.beginPath(); c.arc(50, 50, 10, 0, 7);
  r.push(c.isPointInPath(60, 50), c.isPointInPath(50, 60), c.isPointInPath(40, 50));
  c.beginPath(); c.moveTo(10, 10); c.lineTo(30, 30);
  r.push(c.isPointInPath(20, 20), c.isPointInPath(20, 20.5));
  c.beginPath(); c.moveTo(10, 10); c.lineTo(10, 10);
  r.push(c.isPointInPath(10, 10));
  return r;
});

await run('imageData', () => {
  const r = [];
  const buf = new ArrayBuffer(4 * 4 * 2 + 8);
  const a = new Uint8ClampedArray(buf, 8, 4 * 4 * 2);
  const d = new ImageData(a, 4, 2);
  r.push(d.data === a, d.data.buffer === buf, d.data.byteOffset, d.width, d.height);
  a[0] = 200; a[3] = 255;
  const c = mk(10, 10);
  c.putImageData(d, 0, 0);
  r.push(px(c, 0, 0));
  a[1] = 100;
  c.putImageData(d, 0, 0);
  r.push(px(c, 0, 0));
  structuredClone(buf, { transfer: [buf] });
  r.push(d.data === a, d.data.length, d.width);
  for (const f of [() => c.putImageData(d, 0, 0), () => structuredClone(d)]) {
    try { f(); r.push('ok'); } catch (e) { r.push(e.name); }
  }
  return r;
});

await run('detachedBitmap', async () => {
  const d = new ImageData(2, 2);
  d.data.buffer.transfer();
  try { const b = await createImageBitmap(d); return 'ok ' + b.width; } catch (e) { return e.name; }
});

await run('detachedOwn', () => {
  const c = mk(4, 4);
  const d = c.createImageData(2, 2);
  d.data.buffer.transfer();
  try { c.putImageData(d, 0, 0); return 'ok'; } catch (e) { return e.name + ': ' + e.message; }
});

await run('transfer', async () => {
  const r = [];
  const s = mk(4, 2); s.fillStyle = '#0f0'; s.fillRect(0, 0, 4, 2);
  const b = await createImageBitmap(s.canvas);
  const m = structuredClone(b, { transfer: [b] });
  r.push(b.width, b.height, m.width, m.height, m instanceof ImageBitmap);
  const listOnly = await createImageBitmap(s.canvas);
  structuredClone(null, { transfer: [listOnly] });
  r.push(listOnly.width);
  try { structuredClone(b, { transfer: [b] }); r.push('ok'); } catch (e) { r.push(e.name); }
  const o = new OffscreenCanvas(30, 20);
  const p = structuredClone(o, { transfer: [o] });
  r.push(o.width, o.height, p.width, p.height, p instanceof OffscreenCanvas);
  try { structuredClone(o, { transfer: [o] }); r.push('ok'); } catch (e) { r.push(e.name); }
  try { o.getContext('2d'); r.push('context'); } catch (e) { r.push(e.name); }
  const q = new OffscreenCanvas(3, 3); q.getContext('2d');
  try { structuredClone(q, { transfer: [q] }); r.push('ok'); } catch (e) { r.push(e.name); }
  r.push(q.width);
  try { structuredClone(new OffscreenCanvas(1, 1)); r.push('ok'); } catch (e) { r.push(e.name); }
  const el = document.createElement('canvas'); el.width = 7; el.height = 8;
  const off = el.transferControlToOffscreen();
  const moved = structuredClone(off, { transfer: [off] });
  r.push(off.width, moved.width, moved.height);
  return r;
});

await run('convertNoContext', async () => {
  try { const b = await new OffscreenCanvas(3, 3).convertToBlob(); return 'ok ' + b.size; } catch (e) { return e.name + ': ' + e.message; }
});

await run('colorSpace', () => {
  const r = [];
  for (const color of ['#f00', '#0f0', '#00f', '#808080', 'rgb(200, 100, 50)', 'rgba(255, 0, 0, 0.5)']) {
    const c = mk(4, 4);
    c.fillStyle = color; c.fillRect(0, 0, 4, 4);
    const p3 = c.getImageData(0, 0, 1, 1, { colorSpace: 'display-p3' });
    const w = mk(4, 4, { colorSpace: 'display-p3' });
    w.fillStyle = color; w.fillRect(0, 0, 4, 4);
    const own = w.getImageData(0, 0, 1, 1), back = w.getImageData(0, 0, 1, 1, { colorSpace: 'srgb' });
    c.putImageData(p3, 1, 1);
    w.putImageData(c.getImageData(0, 0, 1, 1), 1, 1);
    r.push([color, p3.colorSpace, p3.data.join(), own.colorSpace, own.data.join(), back.data.join(), px(c, 1, 1), w.getImageData(1, 1, 1, 1).data.join()].join(' '));
  }
  return r;
});

await run('float16', () => {
  const d = new ImageData(2, 1, { pixelFormat: 'rgba-float16' });
  const c = mk(4, 4);
  c.fillStyle = 'rgba(255, 128, 0, 1)'; c.fillRect(0, 0, 4, 4);
  const g = c.getImageData(0, 0, 1, 1, { pixelFormat: 'rgba-float16' });
  const r = [d.data.constructor.name, d.data.length, d.pixelFormat, g.data.constructor.name, Array.from(g.data).join()];
  d.data.set([0.5, 1.5, -1, 1, 0, 0, 1, 0.5]);
  c.putImageData(d, 0, 0);
  r.push(px(c, 0, 0), px(c, 1, 0), c.createImageData(d).data.constructor.name);
  return r;
});

await run('emoji', () => {
  const r = [];
  for (const [text, font] of [['\u{1F600}', '40px sans-serif'], ['\u{1F600}', '16px Helvetica'], ['❤️', '40px sans-serif'], ['\u{1F1FA}\u{1F1F8}', '40px sans-serif'], ['a\u{1F600}b', '40px Helvetica'], ['\u{1F468}‍\u{1F469}‍\u{1F467}', '40px sans-serif']]) {
    const c = mk(150, 80);
    c.font = font;
    const m = c.measureText(text);
    c.fillText(text, 5, 55);
    const d = c.getImageData(0, 0, 150, 80).data;
    let n = 0, x0 = 999, x1 = -1, y0 = 999, y1 = -1, coloured = 0;
    for (let i = 0; i < d.length; i += 4) {
      if (d[i + 3] < 64) continue;
      const x = (i / 4) % 150, y = Math.floor(i / 600);
      n++; x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y);
      if (d[i] !== d[i + 1] || d[i + 1] !== d[i + 2]) coloured++;
    }
    r.push({ text, font, w: m.width, l: m.actualBoundingBoxLeft, rr: m.actualBoundingBoxRight, a: m.actualBoundingBoxAscent, d: m.actualBoundingBoxDescent, n, coloured, box: [x0, y0, x1, y1] });
  }
  return r;
});

await run('maxWidth', () => {
  const r = [];
  for (const w of [Infinity, -Infinity, NaN, 0, -1, 1e300]) {
    const c = mk(100, 50);
    c.font = '30px Helvetica';
    c.fillText('WWW', 0, 30, w);
    c.strokeText('WWW', 0, 30, w);
    r.push(String(w) + ' ' + (c.getImageData(0, 0, 100, 50).data.some((v) => v !== 0) ? 'drawn' : 'nothing'));
  }
  return r;
});

return out;
