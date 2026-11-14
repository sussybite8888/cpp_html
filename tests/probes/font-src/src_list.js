// @font-face src list serialization (CSS Fonts 4 4.3.1): components with an unsupported format()/tech() are kept in
// the list (they are skipped when loading); the descriptor is invalid only when no component parses.
const cases = [
  'url(a.woff2) format("woff2 supports variations"), url(b.woff2) format("woff2-variations")',
  'url(a.woff2) format("woff2-variations")',
  'url(a) format(bogus)',
  'url(a) format("bogus")',
  'url(a) format(bogus), url(b)',
  'url(a) tech(bogus), url(b)',
  'url(a) tech(variations, bogus)',
  'url(a) tech(bogus)',
  'url(a) format("woff2") tech(bogus), local(x)',
  'url(a) bogus, url(b)',
  'url(a), bogus, url(b)',
  'url(a), local(), url(b)',
  'url(a), url(b) format(woff2) format(woff)',
  'url(a) format(woff) tech(variations) tech(palettes), url(b)',
  'bogus',
  'url(a) format(1)',
  'url(a) format(WOFF2), url(b) format("WOFF2")',
  ', url(a),',
];
const out = [];
for (const c of cases) {
  const st = document.createElement('style');
  st.textContent = '@font-face { font-family: T; src: ' + c + '; }';
  document.head.appendChild(st);
  const r = st.sheet.cssRules[0];
  out.push([c, r ? r.style.getPropertyValue('src') : null]);
  st.remove();
}
return out;
