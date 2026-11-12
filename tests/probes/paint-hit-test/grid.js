// elementFromPoint, elementsFromPoint and caretPositionFromPoint on a grid of viewport points plus just inside the corners of
// every visible element's first client rect. `node` is the point, so both engines are asked the same question.
const path = (n) => {
  const parts = [];
  for (let e = n; e && e.nodeType; e = e.parentNode) {
    if (e.nodeType === 9) break;
    if (e.nodeType === 11) { parts.push('#shadow'); continue; }
    let i = 1;
    for (let s = e.previousSibling; s; s = s.previousSibling) i++;
    parts.push((e.nodeType === 1 ? e.localName : '#text') + '[' + i + ']');
  }
  return parts.reverse().join('/');
};
const width = document.documentElement.clientWidth, height = document.documentElement.clientHeight;
const points = new Map();
const add = (x, y) => {
  x = Math.round(x * 64) / 64; y = Math.round(y * 64) / 64;
  if (x >= 0 && y >= 0 && x < width && y < height && points.size < 300) points.set(x + ',' + y, [x, y]);
};
for (let gx = 0; gx < 12; gx++) for (let gy = 0; gy < 7; gy++) add(13 + gx * 107.3, 9 + gy * 101.7);
for (const el of document.querySelectorAll('*')) {
  const r = el.getClientRects()[0];
  if (!r || r.width <= 0 || r.height <= 0) continue;
  add(r.left + 1.5, r.top + 1.5);
  add(r.right - 1.5, r.bottom - 1.5);
}
const out = [];
for (const [x, y] of points.values()) {
  const hit = document.elementFromPoint(x, y);
  let list = null, caret = null;
  try { list = document.elementsFromPoint(x, y).map(path).join(' '); } catch (e) { list = 'error'; }
  try {
    const c = document.caretPositionFromPoint(x, y);
    caret = c ? path(c.offsetNode) + ':' + c.offset : null;
  } catch (e) { caret = 'error'; }
  out.push({ node: x + ',' + y, x, y, hit: hit ? path(hit) : null, list, caret });
}
return out;
