// elementFromPoint at the centre of every visible element's first client rect that lies in the viewport (CSSOM View §5).
// Each record: the element's path, the point, and the path of the element found there (null for none).
const path = (el) => {
  const parts = [];
  for (let e = el; e && e.nodeType === 1; e = e.parentElement) {
    let i = 1;
    for (let s = e.previousElementSibling; s; s = s.previousElementSibling) i++;
    parts.push(e.localName + '[' + i + ']');
  }
  return parts.reverse().join('/');
};
const out = [];
const width = document.documentElement.clientWidth, height = document.documentElement.clientHeight;
for (const el of document.querySelectorAll('*')) {
  let visible = true;   // display: none and contents have no rects; a hidden element is skipped here
  try { visible = getComputedStyle(el).visibility === 'visible'; } catch (e) {}
  if (!visible) continue;
  let r;
  try { r = el.getClientRects()[0]; } catch (e) { continue; }   // an element the engine cannot wrap
  if (!r || r.width <= 0 || r.height <= 0) continue;
  const x = r.left + r.width / 2, y = r.top + r.height / 2;
  if (!(x >= 0 && y >= 0 && x < width && y < height)) continue;
  const hit = document.elementFromPoint(x, y);
  out.push({ node: path(el), x: Math.round(x * 64) / 64, y: Math.round(y * 64) / 64, hit: hit ? path(hit) : null });
}
return out;
