// restyle_equivalence probe (tests/perf/restyle_equivalence.py, html_render --probe): runs the page's
// window.scenario.mutate() after the first frame, snapshots the computed style of every element and of its ::before,
// ::after and ::marker (every property) plus every element's box, then disables every style sheet of every tree scope,
// lets a frame pass, enables them again (rule sets rebuilt, the whole tree restyled) and snapshots again. Incremental
// sheet invalidation, pseudo-element skipping and the rule buckets must give what a full restyle gives.
const frame = () => new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve, 0)));
const scopes = () => {
  const out = [document];
  const walk = (root) => {
    for (const e of root.querySelectorAll('*')) {
      if (e.shadowRoot) {
        out.push(e.shadowRoot);
        walk(e.shadowRoot);
      }
    }
  };
  walk(document);
  return out;
};
const snapshot = () => {
  const result = {};
  const visit = (root, prefix) => {
    let i = 0;
    for (const e of root.querySelectorAll('*')) {
      const key = prefix + '/' + (i++) + ':' + e.localName + (e.id ? '#' + e.id : '');
      for (const pseudo of [null, '::before', '::after', '::marker']) {
        const cs = getComputedStyle(e, pseudo);
        const values = [];
        for (let k = 0; k < cs.length; k++) values.push(cs[k] + ': ' + cs.getPropertyValue(cs[k]));
        result[key + (pseudo || '')] = values.join('; ');
      }
      const r = e.getBoundingClientRect();
      result[key + ' box'] = [r.x, r.y, r.width, r.height].join(' ');
      if (e.shadowRoot) visit(e.shadowRoot, key);
    }
  };
  visit(document, '');
  return result;
};
await frame();
await window.scenario.mutate();
await frame();
const incremental = snapshot();
const failures = window.scenario.expect ? window.scenario.expect() : [];
const disabled = [], adopted = [];
for (const scope of scopes()) {
  for (const sheet of scope.styleSheets) {
    if (!sheet.disabled) {
      sheet.disabled = true;
      disabled.push(sheet);
    }
  }
  if (scope.adoptedStyleSheets.length) {
    adopted.push([scope, [...scope.adoptedStyleSheets]]);  // a copy: the array is live
    scope.adoptedStyleSheets = [];
  }
}
getComputedStyle(document.documentElement).color;
await frame();
for (const sheet of disabled) sheet.disabled = false;
for (const [scope, sheets] of adopted) scope.adoptedStyleSheets = sheets;
await frame();
const full = snapshot();
const differences = [];
for (const key of new Set([...Object.keys(incremental), ...Object.keys(full)])) {
  if (incremental[key] === full[key]) continue;
  const a = (incremental[key] || '').split('; '), b = (full[key] || '').split('; ');
  const changed = a.filter((v) => !b.includes(v)).slice(0, 4);
  differences.push(key + ': incremental ' + changed.join('; ') + ' | full ' +
                   b.filter((v) => !a.includes(v)).slice(0, 4).join('; '));
}
return {entries: Object.keys(full).length, failures, differences};
