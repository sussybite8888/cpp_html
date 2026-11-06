// Small-size slopes: does Chrome round the average width of hinted families (Arial) but not of others?
const out = {};
function width(attrs, font) {
  const e = document.createElement('input');
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  e.style.cssText = 'position:absolute;left:0;top:0;padding:0;border:0;margin:0;box-sizing:content-box;font:' + font;
  document.body.appendChild(e);
  const r = e.getBoundingClientRect().width;
  e.remove();
  return r;
}
for (const f of ['Arial', 'Verdana', 'Georgia', 'Tahoma', 'Trebuchet MS', 'Menlo', 'Courier New', 'Avenir', 'Futura', 'Optima', 'Palatino', 'Skia', 'Helvetica Neue', 'system-ui', 'Comic Sans MS', 'Impact', 'Baskerville', 'Didot']) for (const s of [11, 12, 13.3333, 14, 15, 16, 18, 20]) {
  const q = f.includes(' ') ? '"' + f + '"' : f;
  const font = s + 'px ' + q;
  out[f + '@' + s] = [width({ size: 1 }, font), width({ size: 20 }, font), width({ size: 100 }, font)];
}
return out;
