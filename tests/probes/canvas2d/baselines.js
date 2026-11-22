// canvas2d: where textBaseline top/middle/bottom sit (the em-box edges) per font and size in Chrome 157 on macOS:
// fontBoundingBoxAscent/Descent under each baseline, from which the em ascent and descent follow.
const c = document.createElement('canvas').getContext('2d');
const rows = [];
for (const f of ['Helvetica', 'Times', 'Arial', 'Menlo', 'Georgia', '"Times New Roman"', 'Verdana', 'Courier', '"Hiragino Sans"', 'system-ui', 'sans-serif', 'serif', 'monospace', '"Courier New"', 'Tahoma'])
  for (const s of [7, 10, 13, 16, 20, 24, 32, 100]) {
    const r = { f, s };
    for (const b of ['alphabetic', 'top', 'middle', 'bottom', 'hanging', 'ideographic']) {
      c.font = s + 'px ' + f; c.textBaseline = b;
      const m = c.measureText('Hxg');
      r[b] = [m.fontBoundingBoxAscent, m.fontBoundingBoxDescent];
    }
    rows.push(r);
  }
// One JSON string: the reference stays one line (the test parses it again).
return JSON.stringify(rows);
