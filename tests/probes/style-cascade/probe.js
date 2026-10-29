// style-cascade: getComputedStyle values (CSSOM §9) of the probe page's data-p elements, one row per property:
//   id, pseudo-element, property, getComputedStyle(el, pseudo).getPropertyValue(property)
// joined with tabs and newlines into one string (one row per line keeps the reference reviewable). The last row is
// the enumeration of getComputedStyle(#e1) (length, item(i) in order, custom properties included). The C++ test
// (src/style/test/cascade_test.cpp) styles the same page and compares row by row.
const rows = [];
for (const el of document.querySelectorAll('[data-p]')) {
  const pseudo = el.dataset.pseudo || '';
  const cs = getComputedStyle(el, pseudo);
  for (const p of el.dataset.p.split(' ')) rows.push([el.id, pseudo, p, cs.getPropertyValue(p)].join('\t'));
}
const cs = getComputedStyle(document.getElementById('e28'));
const names = [];
for (let i = 0; i < cs.length; i++) names.push(cs.item(i));
rows.push(['e28', '', '__enumeration', names.join(',')].join('\t'));
return rows.join('\n');
