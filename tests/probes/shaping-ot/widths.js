// shaping-ot: canvas measureText widths in Chrome on macOS for fonts shaped through the OpenType path (GSUB,
// GPOS, kern), plus AAT fonts reached through fonts::shape() dispatch, font fallback (emoji, CJK), synthesized
// small caps and synthetic bold. Rows: family, weight, size, font-kerning, font-variant-caps, text, width.
const latin = ['AVATAR', 'To Wa', 'Typography', 'WAVE', 'Yo', 'LT', 'P.', 'fi', 'fl', 'ffi', 'office', 'fluffy',
  'Hamburgefonstiv', 'The quick brown fox jumps over the lazy dog.', '0123456789', '1/2 3⁄4', 'Quick!',
  '“Quoted”', 'é', 'é', 'ä́', 'Tiếng Việt', 'Ελληνικά',
  'Русский язык', 'naïve café', 'x y z w',
  'f‌i', 'fi­ne', 'A‍V', '́', '́a'];
const short = ['AVATAR', 'To Wa', 'office', 'Hamburgefonstiv', '0123456789', 'é', 'Tiếng Việt'];
const cjk = ['日本語のテキスト', '縦書き、「かぎ」。',
  '한국어', '中文字体', 'AB日本', 'ーカー'];
const emoji = ['👍', '👍🏽', '👨‍👩‍👧',
  '🇯🇵', '#️⃣', '☺', '☺️', '☺︎', '❤️',
  '🏳️‍🌈', 'a👍b', '1️⃣2'];
const caps = ['Hello World', 'Small Caps ß', 'iPhone 15'];
const fonts = [
  ['Helvetica', [16], latin], ['Times', [16], latin], ['Menlo', [13], short],
  ['Georgia', [13, 16, 32], latin], ['Arial', [13, 16, 32], latin],
  ['system-ui', [11, 13, 16, 17, 20, 28, 32], latin], ['system-ui', [16], latin, 700],
  ['Times New Roman', [16], latin], ['Verdana', [16], latin], ['Trebuchet MS', [16], latin], ['Avenir', [16], latin],
  ['Tahoma', [16], latin], ['Courier New', [16], latin], ['Impact', [16], short], ['Impact', [16], short, 700],
  ['Luminari', [16], short], ['Chalkduster', [16], short], ['Comic Sans MS', [16], short],
  ['Hiragino Sans', [16], cjk.concat(short)], ['Hiragino Mincho ProN', [16], cjk],
  ['system-ui', [16], emoji], ['Helvetica', [16], emoji],
];
const c = document.createElement('canvas').getContext('2d');
const out = [];
const quote = (f) => (f.includes(' ') ? '"' + f + '"' : f);
for (const [family, sizes, texts, weight = 400] of fonts) {
  for (const size of sizes) {
    for (const kerning of ['auto', 'none']) {
      c.font = weight + ' ' + size + 'px ' + quote(family);
      c.fontKerning = kerning;
      c.fontVariantCaps = 'normal';
      for (const t of texts) out.push([family, weight, size, kerning, 'normal', t, c.measureText(t).width].join('\t'));
    }
  }
}
for (const family of ['Helvetica', 'Georgia', 'Arial', 'system-ui', 'Times New Roman', 'Avenir']) {
  for (const variant of ['small-caps', 'all-small-caps', 'petite-caps', 'unicase']) {
    c.font = '400 16px ' + quote(family);
    c.fontKerning = 'auto';
    c.fontVariantCaps = variant;
    for (const t of caps) out.push([family, 400, 16, 'auto', variant, t, c.measureText(t).width].join('\t'));
  }
}
return out.join('\n');
