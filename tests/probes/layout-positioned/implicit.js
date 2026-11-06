// The used left and top of the pseudo-elements of implicit.html: a layout JSON has no rectangles for those. A page run: chrome_ref.mjs
// tests/probes/layout-positioned/implicit.html --probe tests/probes/layout-positioned/implicit.js --out tests/probes/layout-positioned/implicit.chrome.json
const out = [];
for (const e of document.querySelectorAll('.pa,.pb,.pc,.pd,.pe,.pf,.pg,.ph')) {
  for (const type of ['::before', '::after']) {
    const s = getComputedStyle(e, type);
    if (s.content === 'none') continue;
    out.push({cls: e.className, type, left: s.left, top: s.top, parentTop: e.closest('.c').getBoundingClientRect().top});
  }
}
return out;
