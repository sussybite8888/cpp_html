// Chrome probe for getCTM/getScreenCTM/getBBox of a nested svg and of a <use> with x/y (svg_render_test
// SvgGeometry.NestedSvgAndUseCTMs): node tools/chrome/chrome_ref.mjs --probe tests/probes/svg-layout-paint/ctm.js --out ctm.chrome.json
document.body.style.margin = '0';
var d = document.createElement('div');
d.style.padding = '5px 0 0 3px';
d.innerHTML = '<svg width="200" height="100" viewBox="0 0 100 50" style="display:block"><defs><symbol id="s"><rect width="20" height="20"/></symbol></defs>' +
  '<svg id="n" x="60" y="25" width="30" height="20" viewBox="0 0 10 10" preserveAspectRatio="xMaxYMin slice"><rect width="10" height="10"/></svg>' +
  '<use id="u" href="#s" x="30" y="4"/></svg>';
document.body.appendChild(d);
await new Promise(r => setTimeout(r, 50));
var m = x => [x.a, x.b, x.c, x.d, x.e, x.f];
var b = x => [x.x, x.y, x.width, x.height];
var n = d.querySelector('#n'), u = d.querySelector('#u');
return {nestedCTM: m(n.getCTM()), nestedScreenCTM: m(n.getScreenCTM()), nestedBBox: b(n.getBBox()),
        useCTM: m(u.getCTM()), useScreenCTM: m(u.getScreenCTM()), useBBox: b(u.getBBox())};
