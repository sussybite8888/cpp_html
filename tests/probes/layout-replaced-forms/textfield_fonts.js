// Text field widths of input size=1 and size=20 at 100px (and 16px) for many families: slope = average char width,
// intercept = maxCharWidth - avgCharWidth in Chrome 156 on macOS.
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
const families = ['Arial', 'Verdana', 'Georgia', 'Tahoma', 'Trebuchet MS', 'Menlo', 'Courier New', 'Monaco', 'Avenir', 'Futura', 'Optima', 'Palatino', 'Skia', 'Lucida Grande', 'Geneva', 'Times New Roman', 'Impact', 'Helvetica Neue', 'system-ui', 'Comic Sans MS', 'Gill Sans', 'American Typewriter', 'Baskerville', 'Didot'];
for (const f of families) for (const s of [16, 100]) {
  const q = f.includes(' ') ? '"' + f + '"' : f;
  const font = s + 'px ' + q;
  out[f + '@' + s] = [width({ size: 1 }, font), width({ size: 2 }, font), width({ size: 20 }, font)];
}
return out;
