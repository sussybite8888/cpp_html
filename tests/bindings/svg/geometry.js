// getBBox, getCTM, getScreenCTM, shape geometry methods and the viewBox mapping (SVG 2 sections 5.7, 8.3, 9).
var NS = 'http://www.w3.org/2000/svg';
function el(name, attrs) {
  var e = document.createElementNS(NS, name);
  for (var k in attrs || {}) e.setAttribute(k, attrs[k]);
  return e;
}
// getBBox answers from layout: Blink gives an element outside the document the empty box
// (tests/probes/svg-layout-paint/bbox.chrome.json "detached"), so the boxes are measured in a rendered svg.
function attach(e) {
  var host = document.createElementNS(NS, 'svg');
  document.body.appendChild(host);
  host.appendChild(e);
  return e;
}

test(function() {
  var r = attach(el('rect', { x: '5', y: '6', width: '20', height: '10' }));
  var b = r.getBBox();
  assert_true(b instanceof DOMRect);
  assert_equals([b.x, b.y, b.width, b.height].join(), '5,6,20,10');
  assert_equals(r.getBBox({ stroke: true }).width, 20, 'no layout: the fill box');
  var c = attach(el('circle', { cx: '10', cy: '10', r: '5' }));
  assert_approx_equals(c.getBBox().width, 10, 0.01);
  var line = el('line', { x1: '0', y1: '0', x2: '30', y2: '40' });
  assert_equals(line.getTotalLength(), 50);
  var p = line.getPointAtLength(25);
  assert_true(p instanceof DOMPoint);
  assert_approx_equals(p.x, 15, 1e-3);
  assert_approx_equals(p.y, 20, 1e-3);
  assert_approx_equals(line.getPointAtLength(1000).x, 30, 1e-3);
  assert_approx_equals(line.getPointAtLength(-5).x, 0, 1e-3);
}, 'bounding boxes and path length of basic shapes');

test(function() {
  var path = attach(el('path', { d: 'M0 0 L10 0 L10 10 Z' }));
  assert_approx_equals(path.getTotalLength(), 10 + 10 + Math.SQRT2 * 10, 0.01);
  var b = path.getBBox();
  assert_equals(b.width, 10);
  assert_equals(b.height, 10);
  assert_true(path.isPointInFill({ x: 8, y: 2 }));
  assert_false(path.isPointInFill({ x: 2, y: 8 }));
  path.setAttribute('d', 'M0 0 L10 0 L5 x');
  assert_equals(path.getBBox().width, 10, 'rendered up to the first error');
  path.setAttribute('d', '');
  assert_equals(path.getBBox().width, 0);
  assert_equals(path.getTotalLength(), 0);
  var cubic = el('path', { d: 'M0 0 C 0 10 10 10 10 0' });
  assert_true(cubic.getTotalLength() > 10 && cubic.getTotalLength() < 30);
  var rect = el('rect', { width: '10', height: '10', stroke: 'black', 'stroke-width': '4' });
  assert_true(rect.isPointInStroke({ x: 11, y: 5 }));
  assert_false(rect.isPointInStroke({ x: 5, y: 5 }));
}, 'path data, fill and stroke hit testing');

test(function() {
  var r = attach(el('rect', { width: '10', height: '10', rx: '20' }));
  assert_equals(r.getBBox().width, 10, 'rx clamps to half the width');
  var z = attach(el('rect', { width: '0', height: '10' }));
  assert_equals(z.getBBox().width, 0);
  var e = attach(el('ellipse', { rx: '10' }));
  assert_equals(e.getBBox().height, 20, 'ry defaults to rx');
}, 'rect and ellipse auto radii');

test(function() {
  var d = document.createElement('div');
  d.innerHTML = '<svg width="200" height="100" viewBox="0 0 100 50"><g transform="translate(10 20) scale(2)"><rect id="r" width="5" height="5" transform="translate(1 1)"/></g></svg>';
  document.body.appendChild(d);
  var rect = d.querySelector('#r');
  var ctm = rect.getCTM();
  assert_true(ctm instanceof DOMMatrix);
  assert_equals(ctm.a, 4, 'viewBox scale 2 * group scale 2');
  assert_equals(ctm.e, 20 + 2 * 2, 'viewBox scale * (translate + group scale * rect translate)');
  assert_equals(ctm.f, 40 + 4);
  var svg = d.firstChild;
  assert_equals(svg.getCTM().a, 2, 'the viewBox transform of the outermost svg');
  assert_equals(rect.getScreenCTM().a, 4);
  var g = d.querySelector('g');
  assert_equals(g.getBBox().width, 5);
  assert_equals(g.getBBox().x, 1, 'the child transform maps its box into the group');
}, 'getCTM, getScreenCTM and container boxes');

test(function() {
  var d = document.createElement('div');
  d.innerHTML = '<svg width="100" height="100" viewBox="0 0 10 20" preserveAspectRatio="xMaxYMid meet"><rect id="r" width="1" height="1"/></svg>';
  var m = d.querySelector('#r').getCTM();
  assert_equals(m.a, 5, 'meet: the smaller scale');
  assert_equals(m.e, 50, 'xMax: the free space goes to the left');
  assert_equals(m.f, 0);
  d.firstChild.setAttribute('preserveAspectRatio', 'none');
  var n = d.querySelector('#r').getCTM();
  assert_equals(n.a, 10);
  assert_equals(n.d, 5);
  d.firstChild.setAttribute('preserveAspectRatio', 'xMinYMin slice');
  assert_equals(d.querySelector('#r').getCTM().a, 10, 'slice: the larger scale');
}, 'preserveAspectRatio in the viewBox transform');

test(function() {
  var d = document.createElement('div');
  d.innerHTML = '<svg width="200" height="200"><svg x="10" y="20" width="50" height="50" viewBox="0 0 100 100"><rect id="r" width="1" height="1"/></svg></svg>';
  var m = d.querySelector('#r').getCTM();
  assert_equals(m.a, 0.5);
  assert_equals(m.e, 10);
  assert_equals(m.f, 20);
  var inner = d.querySelector('svg svg');
  assert_equals(inner.ownerSVGElement, d.firstChild);
  assert_equals(inner.viewportElement, d.firstChild);
  assert_equals(d.firstChild.ownerSVGElement, null);
  assert_equals(d.querySelector('#r').ownerSVGElement, inner);
}, 'nested svg viewports');

test(function() {
  var svg = el('svg', { width: '100', height: '100' });
  var a = el('rect', { x: '10', y: '10', width: '10', height: '10' });
  var b = el('rect', { x: '50', y: '50', width: '10', height: '10' });
  svg.appendChild(a);
  svg.appendChild(b);
  var rect = svg.createSVGRect();
  rect.x = 0; rect.y = 0; rect.width = 30; rect.height = 30;
  assert_equals(svg.getIntersectionList(rect, null).length, 1);
  assert_equals(svg.getIntersectionList(rect, null)[0], a);
  assert_true(svg.checkIntersection(a, rect));
  assert_false(svg.checkIntersection(b, rect));
  rect.width = 15; rect.height = 15;
  assert_equals(svg.getEnclosureList(rect, null).length, 0);
  assert_false(svg.checkEnclosure(a, rect));
  rect.width = 25; rect.height = 25;
  assert_true(svg.checkEnclosure(a, rect));
  assert_equals(svg.getElementById('nothing'), null);
  a.id = 'a';
  svg.appendChild(el('g')).appendChild(el('circle', { id: 'deep' }));
  assert_equals(svg.getElementById('a'), a);
  assert_equals(svg.getElementById('deep').localName, 'circle');
  assert_equals(svg.suspendRedraw(100), 1);
  svg.unsuspendRedraw(1);
  svg.unsuspendRedrawAll();
  svg.forceRedraw();
  svg.deselectAll();
  assert_equals(svg.currentScale, 1);
  svg.currentScale = 2;
  assert_equals(svg.currentScale, 2);
  assert_true(svg.currentTranslate instanceof DOMPoint);
  assert_equals(svg.currentTranslate, svg.currentTranslate);
}, 'hit lists, getElementById and the legacy methods');

test(function() {
  var svg = el('svg');
  assert_equals(svg.getCurrentTime(), 0);
  svg.pauseAnimations();
  assert_true(svg.animationsPaused());
  svg.setCurrentTime(3);
  assert_equals(svg.getCurrentTime(), 3);
  svg.unpauseAnimations();
  assert_false(svg.animationsPaused());
  var anim = el('animate', { dur: '2s' });
  svg.appendChild(anim);
  assert_equals(anim.getSimpleDuration(), 2);
  assert_equals(anim.targetElement, svg);
  assert_equals(anim.getCurrentTime(), 3);
  assert_throws_dom('InvalidStateError', function() { anim.getStartTime(); });
  anim.setAttribute('dur', 'indefinite');
  assert_throws_dom('NotSupportedError', function() { anim.getSimpleDuration(); });
  anim.beginElement();
  anim.endElementAt(1);
}, 'SMIL document timeline and animation element queries');

test(function() {
  var t = el('text');
  t.textContent = 'Hello  world';
  assert_equals(t.getNumberOfChars(), 11, 'whitespace collapsed');
  assert_equals(t.getComputedTextLength(), 0);
  assert_throws_dom('IndexSizeError', function() { t.getStartPositionOfChar(11); });
  assert_throws_dom('IndexSizeError', function() { t.getSubStringLength(20, 1); });
  assert_true(t.getStartPositionOfChar(0) instanceof DOMPoint);
  assert_true(t.getExtentOfChar(3) instanceof DOMRect);
  assert_equals(t.getCharNumAtPosition({ x: 1, y: 1 }), -1);
}, 'text content queries without layout');
