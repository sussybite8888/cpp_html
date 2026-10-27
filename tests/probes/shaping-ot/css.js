// shaping-ot: DOM span widths in Chrome on macOS for the CSS properties shapeOptionsFor maps to features.
// Rows: family, size, CSS declarations, text, width (LayoutUnit, 1/64 px).
const cases = [
  ['Times', 'font-variant-ligatures: no-common-ligatures', 'office fluffy'],
  ['Times', 'font-feature-settings: "liga" 0', 'office fluffy'],
  ['Times', 'text-rendering: optimizeSpeed', 'office fluffy'],
  ['Times', 'font-kerning: none', 'AVATAR To Wa'],
  ['Times', 'font-kerning: normal', 'AVATAR To Wa'],
  ['Times', '', 'AVATAR To Wa office'],
  ['system-ui', 'font-variant-numeric: oldstyle-nums tabular-nums', '0123456789 1/2'],
  ['system-ui', 'font-variant-numeric: diagonal-fractions', '1/2 3/4'],
  ['system-ui', 'font-variant-caps: small-caps', 'Hello World'],
  ['system-ui', 'font-feature-settings: "ss01", "cv01"', 'ag 1 Ag'],
  ['system-ui', 'font-variant-position: super', 'x2 Hello'],
  ['Arial', 'font-variant-position: super', 'x2 Hello'],
  ['Arial', 'font-variant-caps: all-small-caps', 'Hello World'],
  ['Georgia', 'font-variant-numeric: lining-nums', '0123456789'],
  ['Georgia', '', 'AVATAR To Wa office'],
  ['Arial', '', 'AVATAR To Wa office'],
  ['Hiragino Sans', 'font-feature-settings: "palt"', '日本語、「か」'],
  ['Hiragino Sans', 'text-spacing-trim: space-all', '縦書き、「かぎ」。'],
  ['Hiragino Sans', '', '縦書き、「かぎ」。'],
];
const out = [];
for (const [family, css, text] of cases) {
  const span = document.body.appendChild(document.createElement('span'));
  span.setAttribute('style', 'white-space: pre; font: 16px "' + family + '"; ' + css);
  span.textContent = text;
  out.push([family, 16, css, text, span.getBoundingClientRect().width].join('\t'));
  span.remove();
}
return out.join('\n');
