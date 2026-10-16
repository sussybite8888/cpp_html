// w0-css: what Chrome does with deeply nested selector arguments and media /
// supports / container conditions (ARCHITECTURE.md §2.4 recursion caps).
function sheet(text) {
  const s = new CSSStyleSheet();
  s.replaceSync(text);
  return s;
}
const out = {};
for (const d of [32, 63, 64, 65, 100, 1000, 10000]) {
  for (const fn of [':is(', ':not(', ':where(', ':nth-child(1 of ', ':has(']) {
    const s = sheet(fn.repeat(d) + 'a' + ')'.repeat(d) + ' { color: red }');
    const r = s.cssRules[0];
    out[fn + d] = s.cssRules.length ? (r.selectorText.length > 60 ? r.selectorText.length : r.selectorText) : 'dropped';
  }
  {
    const s = sheet('@media ' + '('.repeat(d) + 'width' + ')'.repeat(d) + ' { a { color: red } }');
    out['media' + d] = s.cssRules.length ? (s.cssRules[0].media.mediaText.length > 60 ? s.cssRules[0].media.mediaText.length : s.cssRules[0].media.mediaText) : 'dropped';
  }
  {
    const s = sheet('@media ' + '(not '.repeat(d) + '(width)' + ')'.repeat(d) + ' { a { color: red } }');
    out['medianot' + d] = s.cssRules.length ? (s.cssRules[0].media.mediaText.length > 60 ? s.cssRules[0].media.mediaText.length : s.cssRules[0].media.mediaText) : 'dropped';
  }
  {
    const s = sheet('@supports ' + '('.repeat(d) + 'color: red' + ')'.repeat(d) + ' { a { color: red } }');
    out['supports' + d] = s.cssRules.length ? (s.cssRules[0].conditionText.length > 60 ? s.cssRules[0].conditionText.length : s.cssRules[0].conditionText) : 'dropped';
  }
  {
    const s = sheet('@supports ' + 'not ('.repeat(d) + 'color: red' + ')'.repeat(d) + ' { a { color: red } }');
    out['supportsnot' + d] = s.cssRules.length ? (s.cssRules[0].conditionText.length > 60 ? s.cssRules[0].conditionText.length : s.cssRules[0].conditionText) : 'dropped';
  }
  {
    const s = sheet('@container ' + '('.repeat(d) + 'width > 0px' + ')'.repeat(d) + ' { a { color: red } }');
    out['container' + d] = s.cssRules.length ? (s.cssRules[0].conditionText.length > 60 ? s.cssRules[0].conditionText.length : s.cssRules[0].conditionText) : 'dropped';
  }
}
return out;
