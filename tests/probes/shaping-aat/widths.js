// shaping-aat: canvas measureText widths for fonts shaped through AAT (morx, kerx, kern, trak) in Chrome on macOS.
// Rows: family, weight, px size, font-kerning (auto|none), text, width. Texts are single words (Blink's word cache shapes
// space-separated words on their own), so each row is one HarfBuzz shaping call in Chrome.
const latin = ['AVATAR', 'Wa', 'To', 'Ty', 'LT', 'Yo', 'fi', 'fl', 'ffi', 'ffl', 'office', 'Th', 'st', 'ct', 'Typography',
  'Hamburgefonstiv', 'abcdefghijklmnopqrstuvwxyz', 'ABCDEFGHIJKLMNOPQRSTUVWXYZ', '0123456789', 'Zapfino', 'Quick!',
  'Ligatures', 'Affluent', 'Gg', 'The', 'été', 'été', 'V.A.', '“Quoted”', 'x‍y', 'fi­ne'];
const fonts = [
  ['Zapfino', [16, 32], latin],
  ['Apple Chancery', [13, 24], latin],
  ['Helvetica', [16], latin],
  ['Helvetica', [16], latin, 300],
  ['Helvetica Neue', [16], latin, 300],
  ['Helvetica Neue', [16], latin, 700],
  ['Helvetica Neue', [16], latin],
  ['Times', [16], latin],
  ['Lucida Grande', [16], latin],
  ['Menlo', [13], ['->', '!=', '==', '<=', 'fi', 'Menlo', '{}[]', 'www']],
  ['Geeza Pro', [16, 24], ['مرحبا', 'العربية', 'لا',
    'سلام', 'الله', 'مَرْحَبًا',
    '١٢٣', 'ببب', 'كتاب', 'في', 'لله',
    'محمد', 'عـــل', 'تتتتت']],
  ['Arial Hebrew', [16], ['שלום', 'עִבְרִית', 'בּ',
    'שָׁלוֹם', 'ישראל']],
  ['Apple SD Gothic Neo', [16], ['한국어', '안녕하세요', '각',
    '한글']],
  ['system-ui', [11, 13, 17, 20, 28], ['Hello', 'AVATAR', 'Typography', 'Wa', 'office', 'Hamburgefonstiv', '0123456789',
    'été']],
];
const c = document.createElement('canvas').getContext('2d');
const out = [];
for (const [family, sizes, texts, weight = 400] of fonts) {
  for (const size of sizes) {
    for (const kerning of ['auto', 'none']) {
      c.font = weight + ' ' + size + 'px ' + (family.includes(' ') ? '"' + family + '"' : family);
      c.fontKerning = kerning;
      for (const t of texts) out.push([family, weight, size, kerning, t, c.measureText(t).width].join('\t'));
    }
  }
}
return out.join('\n');
