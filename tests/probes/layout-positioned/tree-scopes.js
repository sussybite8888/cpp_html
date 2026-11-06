// The boxes inside the shadow trees of tree-scopes.html: a layout JSON has no rectangles for those. A page run: chrome_ref.mjs
// tests/probes/layout-positioned/tree-scopes.html --probe tests/probes/layout-positioned/tree-scopes.js --out tests/probes/layout-positioned/tree-scopes.chrome.json
const out = {};
for (const host of document.querySelectorAll('.host')) {
  const box = host.shadowRoot.querySelector('.sq');
  if (!box) continue;
  const r = box.getBoundingClientRect(), c = host.closest('.c').getBoundingClientRect();
  out[box.id] = [r.left - c.left, r.top - c.top, r.width, r.height];
}
return out;
