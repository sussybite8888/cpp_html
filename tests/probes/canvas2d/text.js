// canvas2d: TextMetrics in Chrome (macOS, Chrome 157) for the fonts the corpus uses: every field, with the textAlign,
// textBaseline, direction, letterSpacing, wordSpacing, fontKerning, fontVariantCaps and font-stretch variants.
const c = document.createElement('canvas').getContext('2d');
const keys = ['width', 'actualBoundingBoxLeft', 'actualBoundingBoxRight', 'fontBoundingBoxAscent', 'fontBoundingBoxDescent',
  'actualBoundingBoxAscent', 'actualBoundingBoxDescent', 'emHeightAscent', 'emHeightDescent', 'hangingBaseline',
  'alphabeticBaseline', 'ideographicBaseline'];
const rows = [];
function measure(label, setup, text) {
  c.reset();
  setup(c);
  const m = c.measureText(text);
  const state = {};
  for (const k of ['textAlign', 'textBaseline', 'direction', 'letterSpacing', 'wordSpacing', 'fontKerning', 'fontStretch', 'fontVariantCaps', 'textRendering']) state[k] = c[k];
  rows.push({ label, text, font: c.font, state, m: keys.map(k => m[k]) });
}
const texts = ['Hello, World!', 'Typography AVATAR', 'To Wa', ' leading', 'x', '', 'gjpqy', 'fi fl ffi', 'שלום', 'مرحبا', '日本語', 'a\tb', 'é́'];
for (const f of ['10px sans-serif', '16px Helvetica', '32px Helvetica', '16px Times', '16px "Times New Roman"', '13px Menlo', '16px Georgia', '14px Arial',
  'bold 16px Helvetica', 'italic 16px Helvetica', '16px system-ui', '20px monospace', '20px serif', '20px cursive', '12px Verdana'])
  for (const t of texts.slice(0, 5)) measure('font', c => { c.font = f; }, t);
for (const t of texts) measure('texts', c => { c.font = '24px Helvetica'; }, t);
for (const a of ['left', 'right', 'center', 'start', 'end'])
  for (const d of ['ltr', 'rtl'])
    measure('align', c => { c.font = '20px Helvetica'; c.textAlign = a; c.direction = d; }, 'Align me');
for (const b of ['top', 'hanging', 'middle', 'alphabetic', 'ideographic', 'bottom'])
  measure('baseline', c => { c.font = '20px Helvetica'; c.textBaseline = b; }, 'Hxg');
for (const b of ['top', 'hanging', 'middle', 'alphabetic', 'ideographic', 'bottom'])
  measure('baselineCJK', c => { c.font = '20px "Hiragino Sans"'; c.textBaseline = b; }, '日本語');
for (const ls of ['0px', '2px', '-1px', '0.1em'])
  measure('letterSpacing', c => { c.font = '20px Helvetica'; c.letterSpacing = ls; }, 'Spacing test');
for (const ws of ['0px', '5px', '1em'])
  measure('wordSpacing', c => { c.font = '20px Helvetica'; c.wordSpacing = ws; }, 'a b  c d');
for (const k of ['auto', 'normal', 'none'])
  measure('kerning', c => { c.font = '32px "Times New Roman"'; c.fontKerning = k; }, 'To Wa AVATAR');
for (const k of ['normal', 'small-caps', 'all-small-caps', 'petite-caps', 'unicase', 'titling-caps'])
  measure('caps', c => { c.font = '24px Helvetica'; c.fontVariantCaps = k; }, 'Small Caps Test');
for (const k of ['ultra-condensed', 'condensed', 'normal', 'expanded', 'ultra-expanded'])
  measure('stretch', c => { c.font = '24px Arial'; c.fontStretch = k; }, 'Stretch');
for (const k of ['auto', 'optimizeSpeed', 'optimizeLegibility', 'geometricPrecision'])
  measure('rendering', c => { c.font = '24px Times'; c.textRendering = k; }, 'To Wa fi');
measure('transform', c => { c.font = '20px Helvetica'; c.scale(3, 3); }, 'Scaled');
measure('rel-em', c => { c.font = '2em Helvetica'; }, 'em');
measure('feature', c => { c.font = '20px Helvetica'; c.fontKerning = 'normal'; }, 'AV AV');
// One JSON string: the reference stays one line (the test parses it again).
return JSON.stringify(rows);
