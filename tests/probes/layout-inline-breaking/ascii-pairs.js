// For every pair of printable ASCII characters: does Chrome allow a soft wrap between them? Each cell is the pair inside
// "x<a><b>x" in a zero-width block; a different line top for <a> and <b> means a break. The word-break values use the
// same table except where the result differs, which is what this records. Output: one string of 94 '0'/'1' per <a>.
const modes = { normal: 'word-break:normal', breakAll: 'word-break:break-all', keepAll: 'word-break:keep-all' };
const host = document.createElement('div');
document.body.appendChild(host);
const out = {};
const chars = [];
for (let c = 0x21; c < 0x7f; ++c) chars.push(String.fromCharCode(c));
for (const [name, css] of Object.entries(modes)) {
  host.textContent = '';
  const cells = [];
  for (const a of chars) {
    for (const b of chars) {
      const d = document.createElement('div');
      d.style.cssText = 'width:0;font:16px Helvetica;' + css;
      d.textContent = 'x' + a + b + 'x';
      host.appendChild(d);
      cells.push(d);
    }
  }
  const rows = [];
  const range = document.createRange();
  let k = 0;
  for (const a of chars) {
    let row = '';
    for (const b of chars) {
      const t = cells[k++].firstChild;
      range.setStart(t, 1); range.setEnd(t, 2);
      const ra = range.getClientRects()[0];
      range.setStart(t, 2); range.setEnd(t, 3);
      const rb = range.getClientRects()[0];
      row += ra && rb && Math.abs(ra.top - rb.top) > 1 ? '1' : '0';
    }
    rows.push(row);
  }
  out[name] = rows;
}
host.remove();
return out;
