// css-selectors: specificity as Chrome's cascade shows it (Selectors 4 §16). For each case the selector S is placed
// before a rule R that matches the same element (#t, or the root for & and :scope); the winner of the custom
// property --w is "S" when spec(S) > spec(R) and "R" when spec(S) <= spec(R) (the later rule wins ties).
document.body.innerHTML = '<div id="p" class="p"><div id="t" class="t u v"><span id="s"></span></div></div>';
const cases = [
  [':-webkit-any(#t)', '.t.u'], [':-webkit-any(#t)', '.t'], [':-webkit-any(.t)', 'div'],
  [':is(#t)', '.t.u.v'], [':where(#t)', 'div'], [':not(#x)', '.t.u.v'], [':has(#s)', '.t.u.v'],
  [':nth-child(1 of #t)', '#t'], [':nth-child(1 of #t)', '#t.t'], [':nth-child(1)', '.t'], [':nth-child(1)', 'div'],
  ['&', 'html'], ['& #t', '#t'], [':scope', 'html'], ['& #t', '#t.t'], ['#t', '#t'], [':is(#t, .t)', '#t'],
  ['div:is(.t)', '.t.u'], ['div:is(.t)', '.t'], [':not(.x, #y)', '.t.u'], [':not(.x, #y)', '#t'],
];
const out = {};
for (const [s, r] of cases) {
  const sheet = new CSSStyleSheet();
  sheet.replaceSync(`${s} { --w: S } ${r} { --w: R }`);
  document.adoptedStyleSheets = [sheet];
  const el = (s === '&' || s === ':scope') ? document.documentElement : document.getElementById('t');
  out[`${s} vs ${r}`] = getComputedStyle(el).getPropertyValue('--w').trim() || 'none';
}
return out;
