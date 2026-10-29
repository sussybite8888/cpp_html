// style-cascade @scope probe: getComputedStyle values (CSSOM §9) of scope.html's data-p elements, one row per
// property: id, pseudo-element, property, value, joined with tabs and newlines (the format of probe.js). The C++ test
// (src/style/test/cascade_test.cpp) styles the same page and compares row by row.
const rows = [];
for (const el of document.querySelectorAll('[data-p]')) {
  const pseudo = el.dataset.pseudo || '';
  const cs = getComputedStyle(el, pseudo);
  for (const p of el.dataset.p.split(' ')) rows.push([el.id, pseudo, p, cs.getPropertyValue(p)].join('\t'));
}
return rows.join('\n');
