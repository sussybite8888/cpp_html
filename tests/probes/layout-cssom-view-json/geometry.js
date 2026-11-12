const r64 = (v) => Math.round(v * 64) / 64;
const rect = (r) => [r64(r.x), r64(r.y), r64(r.width), r64(r.height)];
const props = ['width','height','margin-top','margin-right','margin-bottom','margin-left','padding-top','padding-left','top','left','right','bottom','transform','transform-origin','grid-template-columns','grid-template-rows'];
const out = {};
for (const el of document.querySelectorAll('[id]')) {
  const o = {};
  o.offset = [el.offsetTop, el.offsetLeft, el.offsetWidth, el.offsetHeight];
  o.offsetParent = el.offsetParent ? (el.offsetParent.id || el.offsetParent.localName) : null;
  o.client = [el.clientTop, el.clientLeft, el.clientWidth, el.clientHeight];
  o.scroll = [el.scrollTop, el.scrollLeft, el.scrollWidth, el.scrollHeight];
  o.bcr = rect(el.getBoundingClientRect());
  o.rects = Array.from(el.getClientRects(), rect);
  o.cv = [el.checkVisibility(), el.checkVisibility({checkOpacity: true}), el.checkVisibility({checkVisibilityCSS: true}), el.checkVisibility({contentVisibilityAuto: true})];
  const cs = getComputedStyle(el);
  o.style = props.map((p) => cs.getPropertyValue(p));
  out[el.id] = JSON.stringify(o);  // one line per element keeps the recorded result small
}
// scrolling
const sc1 = document.getElementById('sc1');
sc1.scrollTop = 10.5; sc1.scrollLeft = 7.25;
out._frac = [sc1.scrollTop, sc1.scrollLeft];
sc1.scrollTop = 100000; out._max = [sc1.scrollTop, sc1.scrollLeft];
sc1.scrollTop = -5; out._neg = sc1.scrollTop;
const sc2 = document.getElementById('sc2');
out._rtl0 = sc2.scrollLeft; sc2.scrollLeft = -50; out._rtl1 = sc2.scrollLeft; sc2.scrollLeft = 50; out._rtl2 = sc2.scrollLeft; sc2.scrollLeft = -100000; out._rtl3 = sc2.scrollLeft;
const sc3 = document.getElementById('sc3');
out._vrl0 = [sc3.scrollLeft, sc3.scrollTop]; sc3.scrollLeft = -40; out._vrl1 = [sc3.scrollLeft, sc3.scrollTop]; sc3.scrollTop = 33; out._vrl2 = [sc3.scrollLeft, sc3.scrollTop];
document.getElementById('sc4').scrollTop = 20; out._hid = document.getElementById('sc4').scrollTop;
out._se = [document.scrollingElement.localName, document.documentElement.clientWidth, document.documentElement.clientHeight, document.documentElement.scrollWidth, document.documentElement.scrollHeight, document.body.clientWidth, document.body.clientHeight, document.body.scrollWidth, document.body.scrollHeight];
window.scrollTo(30, 40);
out._win = [scrollX, scrollY, document.documentElement.scrollTop, document.documentElement.scrollLeft, document.body.scrollTop];
out._plainAfterScroll = rect(document.getElementById('plain').getBoundingClientRect());
document.getElementById('spanA').scrollIntoView();
out._siv = [scrollX, scrollY];
document.getElementById('abs1').scrollIntoView({block: 'center', inline: 'center'});
out._siv2 = [scrollX, scrollY];
document.getElementById('sc1in').scrollIntoView({block: 'end', inline: 'end'});
out._siv3 = [scrollX, scrollY, sc1.scrollTop, sc1.scrollLeft];
window.scrollTo(0, 0);
// ranges
const range = document.createRange();
range.selectNodeContents(document.getElementById('inl1'));
out._range1 = [rect(range.getBoundingClientRect()), Array.from(range.getClientRects(), rect)];
const tn = document.getElementById('spanA').firstChild;
range.setStart(tn, 5); range.setEnd(tn, 20);
out._range2 = [rect(range.getBoundingClientRect()), Array.from(range.getClientRects(), rect)];
range.setStart(tn, 3); range.setEnd(tn, 3);
out._range3 = [rect(range.getBoundingClientRect()), Array.from(range.getClientRects(), rect)];
range.selectNode(document.getElementById('plain'));
out._range4 = [rect(range.getBoundingClientRect()), Array.from(range.getClientRects(), rect)];
range.selectNode(document.getElementById('none'));
out._range5 = [rect(range.getBoundingClientRect()), Array.from(range.getClientRects(), rect)];
out._types = [typeof document.getElementById('plain').scrollTo(0,0), String(window.scrollTo(0,0)), typeof Element.prototype.getBoxQuads, 'scrollParent' in HTMLElement.prototype, 'currentCSSZoom' in Element.prototype, document.getElementById('plain').currentCSSZoom];
for (const k of Object.keys(out)) if (k[0] === '_') out[k] = JSON.stringify(out[k]);
return out;
