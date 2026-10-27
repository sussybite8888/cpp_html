// shaping-ot: DOM geometry in Chrome on macOS. Rows "range": family, size, text, start, end, Range width (one
// grapheme at a time, so ligatures show how Blink splits their advance); rows "vertical": family, size,
// text-orientation, text, the inline size (height) of a vertical-rl span. DOM sizes are LayoutUnit (1/64 px).
const out = [];
const add = (el) => (document.body.appendChild(el), el);
const ligatures = [['Times', 16, ['office', 'fluffy', 'ffi', 'difficult', 'fjord']], ['Zapfino', 16, ['office', 'Th', 'fi']],
  ['system-ui', 16, ['office', 'fluffy', 'ffi']], ['Avenir', 16, ['office', 'fluffy']],
  ['Hoefler Text', 16, ['office', 'fluffy']]];
for (const [family, size, texts] of ligatures) {
  for (const t of texts) {
    const span = add(document.createElement('span'));
    span.style.font = size + 'px "' + family + '"';
    span.style.whiteSpace = 'pre';
    span.textContent = t;
    const node = span.firstChild;
    out.push(['span', family, size, t, 0, t.length, span.getBoundingClientRect().width].join('\t'));
    for (let i = 0; i < t.length; ++i) {
      const r = document.createRange();
      r.setStart(node, i);
      r.setEnd(node, i + 1);
      out.push(['range', family, size, t, i, i + 1, r.getBoundingClientRect().width].join('\t'));
    }
    span.remove();
  }
}
const vertical = ['日本語のテキスト', '縦書き、「かぎ」。',
  '日本Latin語', 'ーカー！？', 'ABC123', 'あいうえお'];
for (const family of ['Hiragino Sans', 'Hiragino Mincho ProN']) {
  for (const orientation of ['mixed', 'upright', 'sideways']) {
    for (const t of vertical) {
      const div = add(document.createElement('div'));
      div.style.writingMode = 'vertical-rl';
      div.style.textOrientation = orientation;
      const span = div.appendChild(document.createElement('span'));
      span.style.font = '16px "' + family + '"';
      span.style.whiteSpace = 'pre';
      span.textContent = t;
      out.push(['vertical', family, 16, orientation, t, span.getBoundingClientRect().height].join('\t'));
      div.remove();
    }
  }
}
return out.join('\n');
