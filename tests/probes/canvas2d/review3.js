// canvas2d: the third review round, as Chrome on macOS does it (drawImage edges under rotations by quarter turns,
// currentcolor, text weight under gradient and pattern paints).
// Captured with Chrome 159.0.8154.113.
const out = {};
const mk = (w, h) => { const c = document.createElement('canvas'); c.width = w; c.height = h; return c.getContext('2d'); };
const run = async (name, f) => { try { out[name] = await f(); } catch (e) { out[name] = 'throws ' + e.name; } };
const solid = (w, h) => { const s = mk(w, h); s.fillStyle = '#000'; s.fillRect(0, 0, w, h); return s.canvas; };
const row = (c, y) => Array.from({ length: c.canvas.width }, (_, x) => c.getImageData(x, y, 1, 1).data[3]).join();
const col = (c, x) => Array.from({ length: c.canvas.height }, (_, y) => c.getImageData(x, y, 1, 1).data[3]).join();
// 'hard' when every pixel of the drawn image is fully covered or not at all, else 'aa'.
const edges = (c) => {
  const d = c.getImageData(0, 0, c.canvas.width, c.canvas.height).data;
  let partial = 0, painted = 0;
  for (let i = 3; i < d.length; i += 4) { if (d[i] > 0 && d[i] < 255) partial++; if (d[i]) painted++; }
  return painted === 0 ? 'none' : partial ? 'aa' : 'hard';
};

await run('quarterTurns', () => {
  const r = {};
  const P = Math.PI;
  const cases = {
    'rotate(PI/2)': (c) => c.rotate(P / 2), 'rotate(-PI/2)': (c) => c.rotate(-P / 2), 'rotate(PI)': (c) => c.rotate(P),
    'rotate(3PI/2)': (c) => c.rotate(3 * P / 2), 'rotate(2PI)': (c) => c.rotate(2 * P),
    'rotate(90PI/180)': (c) => c.rotate(90 * P / 180), 'four quarters': (c) => { for (let i = 0; i < 4; i++) c.rotate(P / 2); },
    'two eighths': (c) => { c.rotate(P / 4); c.rotate(P / 4); }, 'there and back': (c) => { c.rotate(0.3); c.rotate(-0.3); },
    'rotate(1e-5)': (c) => c.rotate(1e-5), 'rotate(2e-5)': (c) => c.rotate(2e-5), 'rotate(PI/2+1e-5)': (c) => c.rotate(P / 2 + 1e-5),
    'rotate(PI/2+2e-5)': (c) => c.rotate(P / 2 + 2e-5),
    'ninety degree steps': (c) => { for (let i = 0; i < 90; i++) c.rotate(P / 180); },
    'scale rotate': (c) => { c.scale(1.3, 0.7); c.rotate(P / 2); }, 'rotate scale': (c) => { c.rotate(P / 2); c.scale(1.3, 0.7); },
    'mirror rotate(PI)': (c) => { c.scale(-1, 1); c.rotate(P); },
    'DOMMatrix rotate(90)': (c) => c.setTransform(new DOMMatrix().translate(24.4, 24.4).rotate(90)),
    'setTransform 1e-7': (c) => c.setTransform(1, 1e-7, -1e-7, 1, 24.4, 24.4),
    'setTransform 1e-9 quarter': (c) => c.setTransform(1e-9, 1, -1, 1e-9, 24.4, 24.4),
    'transform 1e-7': (c) => c.transform(1, 1e-7, -1e-7, 1, 0, 0),
    'skew 1e-7': (c) => c.transform(1, 0, 1e-7, 1, 0, 0),
    'restore keeps straight': (c) => { c.save(); c.rotate(0.3); c.restore(); c.rotate(P / 2); },
    'reset after rotate': (c) => { c.rotate(0.3); c.resetTransform(); c.translate(24.4, 24.4); c.rotate(P / 2); },
  };
  for (const [name, f] of Object.entries(cases)) {
    const c = mk(48, 48);
    c.translate(24.4, 24.4);
    f(c);
    c.drawImage(solid(8, 8), 0, 0);
    r[name] = edges(c);
  }
  return r;
});

await run('quarterRows', () => {
  const r = [];
  for (const a of [Math.PI / 2, -Math.PI / 2, Math.PI, 3 * Math.PI / 2]) {
    const c = mk(48, 24); c.translate(20.4, 12.4); c.rotate(a); c.drawImage(solid(8, 8), 0, 0);
    r.push(row(c, a === Math.PI || a === -Math.PI / 2 ? 8 : 16) + ' | ' + col(c, a === Math.PI / 2 || a === Math.PI ? 15 : 24));
  }
  return r;
});

// Adjacent tiles, each turned about its centre, at a fractional scale: no seams.
await run('rotatedTiles', () => {
  const r = [];
  for (const k of [1.1, 1.3, 0.77]) {
    const c = mk(72, 72); c.scale(k, k);
    const t = solid(16, 16);
    for (let i = 0; i < 3; i++) for (let j = 0; j < 3; j++) {
      c.save(); c.translate(i * 16 + 8, j * 16 + 8); c.rotate(Math.PI / 2 * ((i + j) % 4)); c.drawImage(t, -8, -8); c.restore();
    }
    const d = c.getImageData(0, 0, Math.floor(48 * k), Math.floor(48 * k)).data;
    let min = 255;
    for (let i = 3; i < d.length; i += 4) min = Math.min(min, d[i]);
    r.push(k + ' ' + min);
  }
  return r;
});

await run('currentColor', () => {
  const r = {};
  const sheet = document.createElement('style');
  sheet.textContent = 'body { color: #fff } .s { color: rgb(9, 8, 7) } .i { color: rgb(20, 30, 40) !important }';
  document.head.appendChild(sheet);
  const cases = {
    'inherited': () => {}, 'sheet': (e) => { e.className = 's'; },
    'inline': (e) => { e.style.color = 'rgb(1, 2, 3)'; }, 'name': (e) => { e.style.color = 'RebeccaPurple'; },
    'hsl': (e) => { e.style.color = 'hsl(120 100% 25% / 0.5)'; }, 'oklch': (e) => { e.style.color = 'oklch(0.5 0.1 40)'; },
    'color()': (e) => { e.style.color = 'color(srgb 1 0 0)'; }, 'calc': (e) => { e.style.color = 'rgb(calc(10 + 5) 0 0)'; },
    'inherit': (e) => { e.style.color = 'inherit'; }, 'var': (e) => { e.style.setProperty('--x', 'red'); e.style.color = 'var(--x)'; },
    'currentcolor': (e) => { e.style.color = 'currentcolor'; }, 'system': (e) => { e.style.color = 'LinkText'; },
    'color-mix': (e) => { e.style.color = 'color-mix(in srgb, red, blue)'; },
    'light-dark': (e) => { e.style.color = 'light-dark(red, blue)'; },
    'inline beats !important sheet': (e) => { e.className = 'i'; e.style.color = 'rgb(1, 2, 3)'; },
    'display none': (e) => { e.style.color = 'rgb(1, 2, 3)'; e.style.display = 'none'; },
    'detached': (e) => { e.style.color = 'rgb(1, 2, 3)'; },
  };
  for (const [name, f] of Object.entries(cases)) {
    const e = document.createElement('canvas');
    f(e);
    if (name !== 'detached') document.body.appendChild(e);
    const g = e.getContext('2d');
    g.fillStyle = '#123'; g.fillStyle = 'currentcolor';
    g.shadowColor = '#123'; g.shadowColor = 'currentColor';
    g.strokeStyle = '#123'; g.strokeStyle = 'color-mix(in srgb, currentcolor, currentcolor)';
    const fill = g.fillStyle, shadow = g.shadowColor, mix = g.strokeStyle;
    const gradient = g.createLinearGradient(0, 0, 1, 0);
    gradient.addColorStop(0, 'currentcolor'); gradient.addColorStop(1, 'currentcolor');
    g.shadowColor = 'transparent'; g.fillStyle = gradient; g.fillRect(0, 0, 2, 2);
    r[name] = [fill, shadow, mix, g.getImageData(0, 0, 1, 1).data.join()].join(' ; ');
    e.remove();
  }
  const o = new OffscreenCanvas(4, 4).getContext('2d');
  o.fillStyle = '#123'; o.fillStyle = 'currentcolor';
  r.offscreen = o.fillStyle;
  sheet.remove();
  return r;
});

// Total alpha of stroked and filled text by paint.
await run('textWeight', () => {
  const r = {};
  const linear = (a, b) => (c) => { const g = c.createLinearGradient(0, 0, 80, 0); g.addColorStop(0, a); g.addColorStop(1, b); return g; };
  const pattern = (color) => (c) => { const p = mk(4, 4); p.fillStyle = color; p.fillRect(0, 0, 4, 4); return c.createPattern(p.canvas, 'repeat'); };
  const paints = {
    black: () => '#000', red: () => '#f00', white: () => '#fff',
    redBlue: linear('#f00', '#00f'), whites: linear('#fff', '#fff'), halfRed: linear('rgba(255,0,0,.5)', 'rgba(255,0,0,.5)'),
    patternBlack: pattern('#000'), patternWhite: pattern('#fff'),
  };
  const ink = (c) => { const d = c.getImageData(0, 0, c.canvas.width, c.canvas.height).data; let s = 0; for (let i = 3; i < d.length; i += 4) s += d[i]; return s; };
  for (const [name, paint] of Object.entries(paints)) {
    for (const [size, width] of [[14, 1], [40, 1], [40, 3]]) {
      const c = mk(160, 110); c.font = `bold ${size}px Arial`; c.lineWidth = width; c.strokeStyle = paint(c); c.strokeText('OX', 4, 90);
      r[`stroke ${size} ${width} ${name}`] = ink(c);
    }
    for (const size of [14, 40]) {
      const c = mk(160, 110); c.font = `${size}px Arial`; c.fillStyle = paint(c); c.fillText('OX', 4, 90);
      r[`fill ${size} ${name}`] = ink(c);
    }
  }
  return r;
});

return out;
