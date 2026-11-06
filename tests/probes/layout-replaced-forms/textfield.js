// Content-box width of <input size=N> and <textarea cols=N> in the default control font and in explicit fonts: the
// slope per character is Blink's average char width, the intercept maxCharWidth - avgCharWidth.
const out = { input: {}, textarea: {}, fonts: {} };
function width(tag, attrs, style) {
  const e = document.createElement(tag);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  e.style.cssText = 'position:absolute;left:0;top:0;padding:0;border:0;margin:0;box-sizing:content-box;' + (style || '');
  document.body.appendChild(e);
  const r = e.getBoundingClientRect().width;
  const cs = getComputedStyle(e);
  const font = cs.fontFamily + '|' + cs.fontSize;
  e.remove();
  return [r, font];
}
for (const n of [1, 2, 5, 10, 20, 30, 40, 100]) {
  out.input[n] = width('input', { size: n });
  out.textarea[n] = width('textarea', { cols: n, rows: 2 });
}
for (const f of ['13px Arial', '13.3333px Arial', '14px Arial', '16px Arial', '12px Arial', '11px Arial', '16px Helvetica', '13.3333px monospace', '16px Times', '16px Georgia', '20px Verdana', '13.3333px system-ui']) {
  out.fonts[f] = [width('input', { size: 20 }, 'font:' + f)[0], width('input', { size: 10 }, 'font:' + f)[0], width('input', { size: 1 }, 'font:' + f)[0]];
}
return out;
