// style-fontfaceset: Chrome's FontFace / FontFaceSet behaviour (CSS Font Loading 3), one row per observation, tab
// separated, rows joined with newlines (the result is one JSON string):
//   desc    <descriptor>  <input>  "<status>|<normalized attribute value>" of new FontFace('F', 'url(x)', {descriptor: input})
//   family  family        <input>  "<status>|<family attribute>" of new FontFace(input, 'url(x)')
//   src     src           <input>  "<status>" of new FontFace('F', input)
//   set     <descriptor>  <input>  "ok|<value>" or "<exception name>" of face.descriptor = input
//   buffer  <name>        <n>      status of a face from bytes (valid font, truncated, garbage)
//   check   check         <font>   check() result or exception name; "load" rows: load() settle (resolved count / name)
//   state   <what>        -        status / size / ready observations of a data: URL face
const rows = [];
const row = (...cells) => rows.push(cells.map(String).join('\t'));
const FONT_B64 = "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";
const bytes = Uint8Array.from(atob(FONT_B64), c => c.charCodeAt(0));
const descriptors = {
  style: ['normal', 'italic', 'oblique', 'oblique 10deg', 'oblique 0deg', 'oblique 10deg 20deg', 'oblique 100deg', 'OBLIQUE 5DEG', 'bold', ''],
  weight: ['normal', 'bold', '400', '100 900', '900 100', '0', '1001', 'bolder', 'lighter', '1.5', '700.0', 'BOLD', '', 'calc(100 + 200)'],
  stretch: ['normal', 'condensed', '50% 200%', '75%', '-1%', 'ULTRA-CONDENSED', '100', 'wider', '10.50%'],
  unicodeRange: ['U+0-7F', 'u+0-7f', 'U+4??', 'U+0025-00FF, U+4??', 'U+110000', 'U+5-1', 'junk', 'U+0-7F,U+80-FF', '', 'U+??????'],
  featureSettings: ['normal', '"liga" 0', '"liga"', 'liga', '"ss01" on, "kern" off', '"abcde" 1'],
  variationSettings: ['normal', '"wght" 500', '"wght" 500, "wdth" 75', 'wght 500'],
  display: ['auto', 'block', 'swap', 'fallback', 'optional', 'SWAP', 'never', ''],
  ascentOverride: ['normal', '90%', '0%', '-10%', '90', '12.50%', 'NORMAL'],
  descentOverride: ['normal', '25%'],
  lineGapOverride: ['normal', '0%', '1000%'],
};
for (const [d, inputs] of Object.entries(descriptors)) {
  for (const input of inputs) {
    const f = new FontFace('F', 'url(x)', {[d]: input});
    row('desc', d, input, f.status + '|' + f[d]);
    f.loaded.catch(() => {});
  }
  for (const input of inputs) {
    const f = new FontFace('F', 'url(x)');
    let r;
    try { f[d] = input; r = 'ok|' + f[d]; } catch (e) { r = e.name; }
    row('set', d, input, r);
  }
}
for (const input of ['Foo', 'Foo Bar', '"Foo Bar"', "'Foo Bar'", 'a b c', '"a\\"b"', 'serif', 'sans-serif', 'inherit', 'default', 'Foo, Bar', '', '123', '"123"', 'Foo  Bar', 'FOO', '\\66oo', '"Foo\\\nBar"']) {
  const f = new FontFace(input, 'url(x)');
  row('family', 'family', input, f.status + '|' + f.family);
  f.loaded.catch(() => {});
}
for (const input of ['url(x)', 'url("x")', "url('x')", 'url(x) format(woff2)', 'url(x) format("woff2")', 'url(x) format(bogus)', 'url(x) tech(variations)',
    'url(x) tech(bogus)', 'url(x) format(woff2) tech(variations)', 'url(x) tech(variations) format(woff2)', 'local(Foo)', 'local("Foo Bar")',
    'local(Foo Bar)', 'url(x), local(Foo)', 'url(x),', ',url(x)', '', 'nonsense', 'url(x) format(woff2) format(woff)', 'url()', 'url(x) foo',
    'URL(x)', 'LOCAL(x)', 'url(x) FORMAT(WOFF2)', 'url(x) tech(color-colrv1, variations)', 'url(x) tech(variations,)', 'url(x) format(svg)',
    'url(x) format(embedded-opentype)']) {
  const f = new FontFace('F', input);
  row('src', 'src', input, f.status);
  f.loaded.catch(() => {});
}
for (const n of [0, 10, 100, 1000, bytes.length - 1, bytes.length]) {
  const f = new FontFace('B', bytes.slice(0, n));
  row('buffer', 'truncated', n, f.status);
  f.loaded.catch(() => {});
}
row('buffer', 'arraybuffer', bytes.length, new FontFace('B', bytes.buffer.slice(0)).status);
row('buffer', 'empty', 0, new FontFace('B', new Uint8Array(0)).status);
row('buffer', 'dataview', bytes.length, new FontFace('B', new DataView(bytes.buffer.slice(0))).status);
for (const font of ['12px Foo', 'bold 12px Foo', 'italic bold 12px/2 "Foo Bar", serif', '12px', '', 'Foo', '12px 12px', 'inherit', 'caption', '12px serif', 'small-caps 12px Foo',
    '12px Foo !important', 'calc(1px + 2px) Foo', 'condensed 12px Foo', '1em Foo', 'larger Foo', '12px "unclosed', 'bold bold 12px Foo', '12pt Foo, Bar']) {
  let r;
  try { r = document.fonts.check(font); } catch (e) { r = e.name; }
  row('check', 'check', font, r);
}
const done = [];
for (const font of ['12px Foo', 'garbage', '']) {
  try { const n = (await document.fonts.load(font)).length; done.push(['load', 'load', font, 'resolved:' + n]); } catch (e) { done.push(['load', 'load', font, e.name]); }
}
done.forEach(r => row(...r));
// state: a data: URL face
{
  const f = new FontFace('S1', 'url(data:font/ttf;base64,' + FONT_B64 + ')');
  row('state', 'initial', '-', f.status + '|' + document.fonts.size + '|' + document.fonts.status);
  const p = f.load();
  row('state', 'after-load-call', '-', f.status);
  row('state', 'load-same-promise', '-', f.load() === p);
  document.fonts.add(f);
  row('state', 'after-add', '-', document.fonts.size + '|' + document.fonts.status);
  const v = await p;
  row('state', 'resolved-with-face', '-', v === f);
  row('state', 'after-settle', '-', f.status + '|' + document.fonts.status);
  row('state', 'add-returns-set', '-', document.fonts.add(f) === document.fonts);
  row('state', 'delete', '-', document.fonts.delete(f) + '|' + document.fonts.delete(f));
  const bad = new FontFace('S2', 'url(data:text/plain,x)');
  try { await bad.load(); row('state', 'bad-load', '-', 'resolved'); } catch (e) { row('state', 'bad-load', '-', e.name + '|' + bad.status); }
  const ev = new FontFaceSetLoadEvent('loadingdone', {fontfaces: [f]});
  row('state', 'event', '-', [ev.type, ev.bubbles, ev.cancelable, ev.isTrusted, ev.fontfaces.length, Object.isFrozen(ev.fontfaces)].join('|'));
}
return rows.join('\n');
