// canvas2d: the second review round, as Chrome on macOS does it (drawImage edges at fractional positions and scales,
// resizing the OffscreenCanvas of a placeholder, stale element styles, viewport and math font sizes, spacing and
// TextMetrics details, composite and shadow colour getters, size-less SVG images).
// Captured with Chrome 159.0.8154.113.
const out = {};
const mk = (w, h, o) => { const c = document.createElement('canvas'); c.width = w; c.height = h; return c.getContext('2d', o); };
const run = async (name, f) => { try { out[name] = await f(); } catch (e) { out[name] = 'throws ' + e.name; } };
const tick = () => new Promise((r) => setTimeout(r, 0));
const frame = () => new Promise((r) => requestAnimationFrame(() => r()));
const alphaRow = (c, y) => Array.from({ length: c.canvas.width }, (_, x) => c.getImageData(x, y, 1, 1).data[3]).join();
const redRow = (c, y) => Array.from({ length: c.canvas.width }, (_, x) => { const d = c.getImageData(x, y, 1, 1).data; return d[0] + '/' + d[3]; }).join();

// A 4x1-column source: red 40, 100, 160, 220 in the red channel so that the sampled source position can be read back.
const stripes = () => { const s = mk(4, 4); for (let i = 0; i < 4; i++) { s.fillStyle = `rgb(${40 + 60 * i},0,0)`; s.fillRect(i, 0, 1, 4); } return s.canvas; };
const solid = (w, h) => { const s = mk(w, h); s.fillStyle = '#f00'; s.fillRect(0, 0, w, h); return s.canvas; };

await run('edges', () => {
  const r = {};
  for (const x of [0.3, 0.5, 0.7, 3.5, 3.49, 3.51]) {
    const c = mk(16, 8); c.drawImage(solid(8, 4), x, 2);
    r['x' + x] = alphaRow(c, 3);
    const d = mk(8, 16); d.drawImage(solid(4, 8), 2, x);
    r['y' + x] = Array.from({ length: 16 }, (_, y) => d.getImageData(3, y, 1, 1).data[3]).join();
  }
  for (const k of [1.3, 0.77]) {
    const c = mk(24, 8); c.scale(k, k); c.drawImage(solid(8, 8), 0, 0); c.drawImage(solid(8, 8), 8, 0);
    r['tiles' + k] = alphaRow(c, 2);
  }
  for (const args of [[3.5, 2, 0.3, 2], [3.2, 2, 0.3, 2], [3, 2, 1.5, 2], [3.6, 2, 0.6, 2]]) {
    const c = mk(8, 8); c.drawImage(solid(4, 4), ...args);
    r['thin' + args] = alphaRow(c, 2);
  }
  return r;
});

await run('mapping', () => {
  const r = {};
  for (const smooth of [false, true]) {
    for (const [x, w] of [[0, 4], [0.3, 4], [0.5, 4], [0.7, 4], [1.5, 4], [0.5, 10], [0.25, 9], [0.6, 2.5]]) {
      const c = mk(12, 4); c.imageSmoothingEnabled = smooth; c.drawImage(stripes(), x, 0, w, 4);
      r[`${smooth} ${x} ${w}`] = redRow(c, 1);
    }
    // a sub-rectangle must not bleed into its neighbours
    for (const [x, w] of [[0.5, 2], [0.3, 7], [0.7, 6]]) {
      const c = mk(12, 4); c.imageSmoothingEnabled = smooth; c.drawImage(stripes(), 1, 0, 2, 4, x, 0, w, 4);
      r[`sub ${smooth} ${x} ${w}`] = redRow(c, 1);
    }
    for (const [name, t] of [['flip', [-1, 0, 0, 1, 10.5, 0]], ['quarter', [0, 1, -1, 0, 4, 0.5]], ['shift', [1, 0, 0, 1, 2.5, 0]]]) {
      const c = mk(12, 12); c.imageSmoothingEnabled = smooth; c.setTransform(...t); c.drawImage(stripes(), 0, 0);
      r[`${name} ${smooth}`] = redRow(c, 2) + ' | ' + Array.from({ length: 8 }, (_, y) => { const d = c.getImageData(2, y, 1, 1).data; return d[0] + '/' + d[3]; }).join();
    }
  }
  return r;
});

await run('shadowEdges', () => {
  const c = mk(20, 8);
  c.shadowColor = '#00f'; c.shadowOffsetX = 8.4;
  c.drawImage(solid(4, 4), 1.5, 2);
  return alphaRow(c, 3);
});

await run('rotated', () => {
  const c = mk(12, 12); c.translate(6, 1); c.rotate(Math.PI / 4); c.drawImage(solid(5, 5), 0, 0);
  return [c.getImageData(6, 1, 1, 1).data[3] > 0, c.getImageData(6, 1, 1, 1).data[3] < 255];
});

await run('placeholderResize', async () => {
  const r = [];
  const state = (e) => [e.width, e.height, e.getAttribute('width'), e.getAttribute('height'), e.getBoundingClientRect().width, e.getBoundingClientRect().height].join();
  for (const context of ['2d', 'none', '2dDraw', 'bitmaprenderer']) {
    const e = document.createElement('canvas'); e.width = 20; e.height = 20; document.body.appendChild(e);
    const o = e.transferControlToOffscreen();
    let g = null;
    if (context !== 'none') g = o.getContext(context === 'bitmaprenderer' ? 'bitmaprenderer' : '2d');
    o.width = 60; o.height = 50;
    if (context === '2dDraw') { g.fillStyle = '#f00'; g.fillRect(0, 0, 60, 50); }
    const sync = state(e);
    await tick();
    const task = state(e);
    await frame(); await frame(); await frame();
    r.push(context + ' sync=' + sync + ' task=' + task + ' raf=' + state(e) + ' off=' + o.width + 'x' + o.height);
    e.remove();
  }
  return r;
});

await run('dirtyStyle', () => {
  const r = [];
  const e = document.createElement('canvas'); document.body.appendChild(e);
  const c = e.getContext('2d');
  e.style.color = 'red'; getComputedStyle(e).color;
  e.style.color = 'blue';
  c.fillStyle = 'currentcolor'; r.push(c.fillStyle);
  e.style.color = 'lime'; c.shadowColor = 'currentColor'; r.push(c.shadowColor);
  e.style.fontSize = '30px'; getComputedStyle(e).fontSize;
  e.style.fontSize = '40px';
  c.font = '2em serif'; r.push(c.font);
  e.style.direction = 'rtl';
  r.push(c.measureText('abc').actualBoundingBoxLeft > 10);
  e.style.direction = '';
  e.style.fontSize = '';
  const s = document.createElement('style'); s.textContent = 'canvas { font-size: 33px }'; document.head.appendChild(s);
  c.font = '1em x'; r.push(c.font);
  s.remove();
  c.font = '1em x'; r.push(c.font);
  e.style.fontSize = '50px';
  c.letterSpacing = '1em'; r.push(c.letterSpacing);
  c.font = '10px x'; r.push(c.font);
  e.style.color = 'rgb(1, 2, 3)'; c.strokeStyle = 'color-mix(in srgb, currentcolor, currentcolor)'; r.push(c.strokeStyle);
  e.style.color = 'rgb(4, 5, 6)';
  const g = c.createLinearGradient(0, 0, 1, 0); g.addColorStop(0, 'currentcolor'); g.addColorStop(1, 'currentcolor'); c.fillStyle = g; c.fillRect(0, 0, 4, 4);
  r.push(Array.from(c.getImageData(1, 1, 1, 1).data).join());
  e.remove();
  return r;
});

await run('fontSizes', () => {
  const r = [];
  const e = document.createElement('canvas'); document.body.appendChild(e);
  const d = mk(10, 10);
  for (const [name, c] of [['element', e.getContext('2d')], ['detached', d]]) {
    for (const f of ['5vw serif', '10vh x', '10vmin x', '10vmax x', '2svw x', '2lvh x', '2dvw x', '5vi x', '5vb x', '10cqw x', 'calc(1px + 1em) x', 'calc(10px*2) x', 'min(10px,20px) x',
      'max(10px, 2vw) x', 'clamp(10px, 5vw, 30px) x', 'calc(50% + 2px) x', 'calc(-5px) x', 'calc(1rem + 1ex) x', '12px/calc(2) x', 'calc(1px + 1s) x', 'calc(2) x', 'min(1em, 1vw) x', 'italic calc(8px + 1vw) serif', '1lh x', '1rlh x', 'calc(1/0 * 1px) x', 'calc(NaN * 1px) x', 'calc(sin(30deg) * 20px) x']) {
      c.font = '10px sans-serif';
      c.font = f;
      r.push(name + ' ' + f + ' => ' + c.font);
    }
  }
  e.remove();
  return r;
});

await run('spacing', () => {
  const r = [];
  const c = mk(10, 10);
  c.font = '20px Arial';
  for (const v of ['1vw', '0', '0px', '-0', 'calc(1px + 2px)', 'calc(1em)', 'min(1px, 2px)', '5%', '1em', '2ch', '1ex', ' 1px', '1PX', '1.5Em', 'normal', '10', 'calc(0)']) {
    c.letterSpacing = '7px';
    c.letterSpacing = v;
    c.wordSpacing = '7px';
    c.wordSpacing = v;
    r.push(v + ' => ' + c.letterSpacing + ' | ' + c.wordSpacing + ' | ' + c.measureText('a b').width.toFixed(2));
  }
  return r;
});

await run('emptyMetrics', () => {
  const r = [];
  const c = mk(10, 10);
  c.font = '16px Arial';
  for (const b of ['top', 'hanging', 'middle', 'alphabetic', 'ideographic', 'bottom']) {
    c.textBaseline = b;
    for (const t of ['', ' ']) {
      const m = c.measureText(t);
      r.push([b, t.length, m.width, m.actualBoundingBoxAscent.toFixed(3), m.actualBoundingBoxDescent.toFixed(3), m.actualBoundingBoxLeft, m.actualBoundingBoxRight].join(' '));
    }
  }
  return r;
});

await run('state', () => {
  const r = [];
  const c = mk(10, 10);
  c.globalCompositeOperation = 'clear'; r.push(c.globalCompositeOperation);
  c.globalCompositeOperation = 'source-over';
  c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 10);
  c.globalCompositeOperation = 'clear'; c.fillStyle = 'rgba(0,0,255,0.5)'; c.fillRect(0, 0, 5, 10);
  r.push(Array.from(c.getImageData(2, 2, 1, 1).data).join() + ' ' + Array.from(c.getImageData(7, 2, 1, 1).data).join());
  c.globalCompositeOperation = 'source-over';
  for (const v of ['color(srgb 1 0 0/.5)', 'color(display-p3 0 1 0)', 'oklch(0.5 0.1 40)', 'lab(50% 20 30 / 0.25)', 'rgb(1 2 3 / 0.5)', 'hsl(0 100% 50%)', 'red', 'transparent', 'currentcolor', '#12345678', 'color-mix(in srgb, red, blue)']) {
    c.shadowColor = v; r.push(v + ' => ' + c.shadowColor);
  }
  return r;
});

await run('strokeText', () => {
  const r = {};
  for (const [fg, bg] of [['#000', '#fff'], ['#fff', '#000'], ['#c00', '#fff']]) {
    for (const w of [0.5, 1, 2, 4]) {
      const c = mk(40, 40);
      c.fillStyle = bg; c.fillRect(0, 0, 40, 40);
      c.strokeStyle = fg; c.lineWidth = w; c.font = 'bold 36px Arial';
      c.strokeText('H', 4, 32);
      r[`${fg} ${w} row`] = Array.from({ length: 36 }, (_, x) => c.getImageData(x, 25, 1, 1).data[1]).join();
      r[`${fg} ${w} col`] = Array.from({ length: 40 }, (_, y) => c.getImageData(19, y, 1, 1).data[1]).join();
      let ink = 0;
      const all = c.getImageData(0, 0, 40, 40).data;
      for (let i = 0; i < all.length; i += 4) ink += Math.abs(all[i + 1] - (bg === '#fff' ? 255 : 0));
      r[`${fg} ${w} ink`] = ink;
    }
  }
  return r;
});

await run('svgSizeless', async () => {
  const r = [];
  for (const attrs of ['viewBox="0 0 10 10"', 'viewBox="0 0 20 10"', 'viewBox="0 0 10 20"', 'viewBox="0 0 40 10"', '', 'width="40" viewBox="0 0 10 20"', 'height="40" viewBox="0 0 20 10"', 'width="50%" height="50%" viewBox="0 0 10 10"']) {
    const img = new Image();
    img.src = 'data:image/svg+xml,' + encodeURIComponent(`<svg xmlns="http://www.w3.org/2000/svg" ${attrs}><rect width="100%" height="100%" fill="red"/></svg>`);
    await img.decode();
    const c = mk(300, 300);
    c.drawImage(img, 0, 0);
    const d = c.getImageData(0, 0, 300, 300).data;
    let w = 0, h = 0;
    for (let x = 0; x < 300; x++) if (d[x * 4 + 3]) w = x + 1;
    for (let y = 0; y < 300; y++) if (d[y * 1200 + 3]) h = y + 1;
    r.push(`${attrs} => natural ${img.naturalWidth}x${img.naturalHeight} drawn ${w}x${h}`);
    const c2 = mk(300, 300);
    c2.drawImage(img, 0, 0, 5, 5, 0, 0, 100, 100);
    r.push('crop ' + Array.from(c2.getImageData(99, 99, 1, 1).data).join());
    try { const b = await createImageBitmap(img); r.push(`bitmap ${b.width}x${b.height}`); } catch (e) { r.push('bitmap ' + e.name); }
  }
  return r;
});

await run('thinLimit', () => {
  const r = [];
  for (const [x, y, w, h] of [[3.4, 2, 1, 2], [3.4, 2, 0.99, 2], [3.4, 2, 1.01, 2], [3.4, 1.4, 0.5, 4], [3.4, 1.4, 4, 0.5]]) {
    const c = mk(10, 8); c.drawImage(solid(4, 4), x, y, w, h);
    r.push(alphaRow(c, 2) + ' | ' + Array.from({ length: 8 }, (_, i) => c.getImageData(3, i, 1, 1).data[3]).join());
  }
  const c = mk(10, 8); c.scale(0.25, 1); c.drawImage(solid(8, 4), 13.6, 2); r.push(alphaRow(c, 2));
  return r;
});

await run('placeholderTiming', async () => {
  const r = [];
  const e = document.createElement('canvas'); e.width = 20; e.height = 20; document.body.appendChild(e);
  const o = e.transferControlToOffscreen();
  o.getContext('2d');
  await frame(); await frame();
  o.width = 40;
  await new Promise((res) => requestAnimationFrame(() => { r.push('raf1 ' + e.width); res(); }));
  r.push('after raf1 ' + e.width);
  await new Promise((res) => requestAnimationFrame(() => { r.push('raf2 ' + e.width); res(); }));
  o.width = 70; o.height = 10; o.width = 30;
  await frame(); await frame(); await frame();
  r.push('coalesced ' + [e.width, e.height]);
  const e2 = document.createElement('canvas'); e2.width = 20; e2.height = 20; document.body.appendChild(e2);
  const o2 = e2.transferControlToOffscreen();
  const b = o2.getContext('bitmaprenderer');
  b.transferFromImageBitmap(await createImageBitmap(solid(50, 40)));
  await frame(); await frame(); await frame();
  r.push('bitmaprenderer ' + [e2.width, e2.height, o2.width, o2.height]);
  o2.width = 33;
  await frame(); await frame(); await frame();
  r.push('bitmaprenderer resized ' + [e2.width, e2.height]);
  const e3 = document.createElement('canvas'); e3.width = 20; e3.height = 20;
  const o3 = e3.transferControlToOffscreen();
  o3.getContext('2d'); o3.width = 45;
  await frame(); await frame(); await frame();
  r.push('detached element ' + [e3.width, e3.getAttribute('width')]);
  const o4 = document.createElement('canvas').transferControlToOffscreen();
  const e5 = document.createElement('canvas'); e5.width = 20; e5.height = 20; document.body.appendChild(e5);
  const o5 = e5.transferControlToOffscreen();
  o5.width = 25; o5.getContext('2d');
  await frame(); await frame(); await frame();
  r.push('resize before context ' + [e5.width, o5.width]);
  let threw = 'no'; try { e5.width = 3; } catch (x) { threw = x.name; }
  r.push('set placeholder width ' + threw);
  e.remove(); e2.remove(); e5.remove();
  return r;
});

await run('clearOp', () => {
  const r = [];
  const get = (c, x) => Array.from(c.getImageData(x, 2, 1, 1).data).join();
  let c = mk(10, 4); c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 4); c.globalCompositeOperation = 'clear'; c.globalAlpha = 0.5; c.fillRect(0, 0, 4, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  c = mk(10, 4); c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 4); c.globalCompositeOperation = 'clear'; c.fillRect(1.5, 0, 3, 4); r.push(get(c, 1) + ' ' + get(c, 4));
  c = mk(10, 4); c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 4); c.globalCompositeOperation = 'clear';
  const s = mk(4, 4); s.fillStyle = 'rgba(0,0,0,0.5)'; s.fillRect(0, 0, 2, 4); c.drawImage(s.canvas, 0, 0); r.push(get(c, 1) + ' ' + get(c, 3));
  c = mk(10, 4); c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 4); c.globalCompositeOperation = 'clear'; c.fillStyle = 'transparent'; c.fillRect(0, 0, 4, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  c = mk(10, 4, { alpha: false }); c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 4); c.globalCompositeOperation = 'clear'; c.fillRect(0, 0, 4, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  c = mk(10, 4); c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 4); c.globalCompositeOperation = 'clear'; c.shadowColor = '#00f'; c.shadowOffsetX = 5; c.fillRect(0, 0, 3, 4); r.push(get(c, 1) + ' ' + get(c, 6) + ' ' + get(c, 9));
  return r;
});

await run('spacingUnits', () => {
  const r = [];
  const c = mk(10, 10);
  c.font = '20px Arial';
  for (const v of ['1rem', '1vh', '1vmin', '1vmax', '1lh', '1rlh', '1cap', '1ic', '10pt', '1cqw', '1in', '-2px', '1e1px', '+3px', '.5px', '3.px', '1dvw']) {
    c.letterSpacing = '7px';
    c.letterSpacing = v;
    r.push(v + ' => ' + c.letterSpacing + ' | ' + c.measureText('abc').width.toFixed(2));
  }
  c.letterSpacing = '1em';
  c.font = '10px Arial';
  r.push('after font ' + c.letterSpacing + ' ' + c.measureText('abc').width.toFixed(2));
  return r;
});

await run('svgSizeless2', async () => {
  const r = [];
  const load = async (attrs) => {
    const img = new Image();
    img.src = 'data:image/svg+xml,' + encodeURIComponent(`<svg xmlns="http://www.w3.org/2000/svg" ${attrs}><rect width="5" height="10" fill="#f00"/><rect x="5" width="5" height="10" fill="#00f"/></svg>`);
    await img.decode();
    return img;
  };
  const extent = (c) => { const w = c.canvas.width, d = c.getImageData(0, 0, w, c.canvas.height).data; let x1 = 0, y1 = 0; for (let y = 0; y < c.canvas.height; y++) for (let x = 0; x < w; x++) if (d[(y * w + x) * 4 + 3]) { x1 = Math.max(x1, x + 1); y1 = Math.max(y1, y + 1); } return x1 + 'x' + y1; };
  const img = await load('viewBox="0 0 10 10"');
  for (const [w, h] of [[400, 200], [100, 250]]) { const c = mk(w, h); c.drawImage(img, 0, 0); r.push(`${w}x${h} ` + extent(c)); }
  const c = mk(400, 200);
  c.drawImage(img, 0, 0, 100, 100, 0, 0, 50, 50);
  r.push('source rect ' + c.getImageData(25, 25, 1, 1).data.join() + ' ' + extent(c));
  const c5 = mk(400, 200);
  c5.drawImage(img, 0, 0, 40, 40);
  r.push('dest size ' + extent(c5) + ' ' + c5.getImageData(10, 20, 1, 1).data.join() + ' ' + c5.getImageData(30, 20, 1, 1).data.join());
  const p = mk(400, 200);
  p.fillStyle = p.createPattern(img, 'no-repeat') ; p.fillRect(0, 0, 400, 200);
  r.push('pattern ' + extent(p));
  const t = mk(400, 200); t.scale(2, 2); t.drawImage(img, 0, 0); r.push('scaled ' + extent(t));
  return r;
});

await run('offscreenFonts', () => {
  const r = [];
  const o = new OffscreenCanvas(10, 10).getContext('2d');
  for (const f of ['5vw x', '10vh x', 'calc(1em + 1rem) x', '10cqw x', '1lh x', '50% x', '2em x', 'calc(3vw + 1px) x']) {
    o.font = '10px sans-serif'; o.font = f; r.push(f + ' => ' + o.font);
  }
  for (const v of ['1rem', '1vw']) { o.font = '20px Arial'; o.letterSpacing = '0px'; o.letterSpacing = v; r.push(v + ' ' + o.letterSpacing + ' ' + o.measureText('abc').width.toFixed(2)); }
  return r;
});

await run('clearImage', () => {
  const r = [];
  const get = (c, x) => Array.from(c.getImageData(x, 2, 1, 1).data).join();
  const fresh = () => { const c = mk(10, 4); c.fillStyle = '#f00'; c.fillRect(0, 0, 10, 4); c.globalCompositeOperation = 'clear'; return c; };
  let c = fresh(); c.fillStyle = 'rgba(0,0,0,0)'; c.beginPath(); c.rect(0, 0, 4, 4); c.fill(); r.push(get(c, 1) + ' ' + get(c, 8));
  c = fresh(); c.fillStyle = c.createPattern(mk(2, 2).canvas, 'repeat'); c.fillRect(0, 0, 4, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  c = fresh(); const g = c.createLinearGradient(0, 0, 10, 0); g.addColorStop(0, 'transparent'); g.addColorStop(1, 'transparent'); c.fillStyle = g; c.fillRect(0, 0, 4, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  c = fresh(); c.lineWidth = 4; c.strokeStyle = 'rgba(0,0,0,0.3)'; c.strokeRect(2, -5, 0, 20); r.push(get(c, 1) + ' ' + get(c, 8));
  c = fresh(); c.filter = 'opacity(0.5)'; c.fillRect(0, 0, 4, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  c = fresh(); c.drawImage(mk(4, 4).canvas, 0, 0); r.push(get(c, 1) + ' ' + get(c, 8));
  c = fresh(); c.clearRect(0, 0, 2, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  c = fresh(); c.globalAlpha = 0; c.fillRect(0, 0, 4, 4); r.push(get(c, 1) + ' ' + get(c, 8));
  return r;
});

return out;
