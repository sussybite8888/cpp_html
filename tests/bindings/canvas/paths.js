// CanvasPath, CanvasDrawPath, Path2D, transforms and hit testing (HTML §4.12.5.1.3, §4.12.5.1.8, §4.12.5.1.9; WPT
// html/canvas/element/{path-objects,transformations,drawing-paths-to-the-canvas}).
function ctx(w, h) {
  var c = document.createElement('canvas');
  c.width = w || 20;
  c.height = h || 20;
  return c.getContext('2d');
}
function px(c, x, y) { return Array.from(c.getImageData(x, y, 1, 1).data).join(); }
var RED = '255,0,0,255', CLEAR = '0,0,0,0';

test(function() {
  var c = ctx();
  c.fillStyle = '#f00';
  c.fillRect(2, 2, 6, 4);
  assert_equals(px(c, 4, 3), RED);
  assert_equals(px(c, 1, 1), CLEAR);
  assert_equals(px(c, 9, 3), CLEAR);
  c.clearRect(0, 0, 20, 20);
  assert_equals(px(c, 4, 3), CLEAR);
  c.strokeStyle = '#f00';
  c.lineWidth = 2;
  c.strokeRect(5, 5, 10, 10);
  assert_equals(px(c, 5, 10), RED);
  assert_equals(px(c, 10, 10), CLEAR);
  c.fillRect(0, 0, 0, 5);  // zero width: nothing
  c.fillRect(NaN, 0, 5, 5);
  c.fillRect(Infinity, 0, 5, 5);
  c.fillRect(18, 18, -4, -4);  // negative sizes mirror the rectangle
  assert_equals(px(c, 16, 16), RED);
}, 'fillRect, strokeRect, clearRect');

test(function() {
  var c = ctx();
  c.lineWidth = 4;
  c.strokeStyle = '#f00';
  c.strokeRect(10, 5, 0, 10);  // a zero-width rectangle strokes as a line
  assert_equals(px(c, 10, 10), RED);
  c.clearRect(0, 0, 20, 20);
  c.strokeRect(5, 5, 0, 0);
  assert_equals(px(c, 5, 5), CLEAR);
}, 'strokeRect degenerate rectangles');

test(function() {
  var c = ctx();
  c.fillStyle = '#f00';
  c.beginPath();
  c.moveTo(0, 0);
  c.lineTo(20, 0);
  c.lineTo(20, 20);
  c.lineTo(0, 20);
  c.closePath();
  c.fill();
  assert_equals(px(c, 10, 10), RED);
  c.clearRect(0, 0, 20, 20);
  c.beginPath();
  c.rect(2, 2, 16, 16);
  c.rect(6, 6, 8, 8);
  c.fill('evenodd');
  assert_equals(px(c, 10, 10), CLEAR, 'evenodd hole');
  assert_equals(px(c, 4, 4), RED);
  c.fill('nonzero');
  assert_equals(px(c, 10, 10), RED, 'nonzero fills the hole (same winding)');
  assert_throws_js(TypeError, function() { c.fill('bogus'); });
  c.clearRect(0, 0, 20, 20);
  c.beginPath();
  c.moveTo(NaN, 0);  // non-finite arguments do nothing
  c.lineTo(10, Infinity);
  c.fill();
  assert_equals(px(c, 1, 1), CLEAR);
}, 'paths and fill rules');

test(function() {
  var c = ctx();
  c.beginPath();
  c.arc(10, 10, 5, 0, 2 * Math.PI);
  assert_true(c.isPointInPath(10, 10));
  assert_false(c.isPointInPath(1, 1));
  assert_true(c.isPointInPath(14, 10));
  assert_false(c.isPointInPath(NaN, 10));
  assert_throws_dom('IndexSizeError', function() { c.arc(0, 0, -1, 0, 1); });
  assert_throws_dom('IndexSizeError', function() { c.arcTo(0, 0, 1, 1, -1); });
  assert_throws_dom('IndexSizeError', function() { c.ellipse(0, 0, -1, 1, 0, 0, 1); });
  c.arc(NaN, 0, 1, 0, 1);  // non-finite: no exception, no effect
  c.beginPath();
  c.ellipse(10, 10, 8, 4, 0, 0, 2 * Math.PI);
  assert_true(c.isPointInPath(16, 10));
  assert_false(c.isPointInPath(10, 16));
  c.beginPath();
  c.ellipse(10, 10, 8, 4, Math.PI / 2, 0, 2 * Math.PI);  // rotated a quarter turn
  assert_true(c.isPointInPath(10, 16));
  assert_false(c.isPointInPath(16, 10));
}, 'arcs and ellipses');

test(function() {
  var c = ctx(40, 40);
  c.fillStyle = '#f00';
  c.beginPath();
  c.moveTo(5, 5);
  c.arcTo(35, 5, 35, 35, 10);
  c.lineTo(35, 35);
  c.lineTo(5, 35);
  c.fill();
  assert_equals(px(c, 20, 20), RED);
  assert_equals(px(c, 34, 6), CLEAR, 'the corner is rounded off');
  assert_equals(px(c, 20, 6), RED);
  c.clearRect(0, 0, 40, 40);
  c.beginPath();  // collinear points: a straight line
  c.moveTo(5, 20);
  c.arcTo(15, 20, 30, 20, 5);
  assert_equals(c.isPointInStroke(10, 20), true);
}, 'arcTo');

test(function() {
  var c = ctx(40, 40);
  c.beginPath();
  c.roundRect(5, 5, 30, 20, 8);
  assert_true(c.isPointInPath(20, 15));
  assert_false(c.isPointInPath(6, 6), 'corner is cut');
  c.beginPath();
  c.roundRect(5, 5, 30, 20, [0, 10]);  // top-left/bottom-right square, others round
  assert_true(c.isPointInPath(6, 6));
  assert_false(c.isPointInPath(34, 6));
  c.beginPath();
  c.roundRect(5, 5, 30, 20, { x: 10, y: 4 });
  assert_false(c.isPointInPath(6, 6));
  c.beginPath();
  c.roundRect(5, 5, 30, 20, [10, { x: 4, y: 4 }]);
  assert_throws_js(RangeError, function() { c.roundRect(0, 0, 10, 10, -1); });
  assert_throws_js(RangeError, function() { c.roundRect(0, 0, 10, 10, [1, 2, 3, 4, 5]); });
  assert_throws_js(RangeError, function() { c.roundRect(0, 0, 10, 10, []); });
  c.beginPath();
  c.roundRect(5, 5, -30, -20, 100);  // negative sizes and oversized radii are fine
  assert_true(c.isPointInPath(-10, -5));
  c.roundRect(NaN, 0, 1, 1, 1);
}, 'roundRect');

test(function() {
  var c = ctx(40, 40);
  c.beginPath();
  c.moveTo(0, 0);
  c.quadraticCurveTo(20, 0, 20, 20);
  c.bezierCurveTo(20, 30, 10, 40, 0, 40);
  c.closePath();
  assert_true(c.isPointInPath(10, 20));
  assert_false(c.isPointInPath(35, 5));
  c.beginPath();
  c.lineTo(10, 10);  // no current point: lineTo acts as moveTo
  c.lineTo(30, 10);
  c.lineTo(30, 30);
  assert_true(c.isPointInStroke(20, 10));
  c.beginPath();
  c.quadraticCurveTo(10, 10, 20, 0);  // no current point: starts at the control point
  assert_true(c.isPointInStroke(12.5, 7.5));
}, 'curves and implicit subpaths');

test(function() {
  var c = ctx(40, 40);
  c.fillStyle = '#f00';
  c.beginPath();
  c.rect(0, 0, 20, 20);
  c.clip();
  c.fillRect(0, 0, 40, 40);
  assert_equals(px(c, 10, 10), RED);
  assert_equals(px(c, 30, 30), CLEAR);
  c.save();
  c.beginPath();
  c.arc(10, 10, 5, 0, 2 * Math.PI);
  c.clip();
  c.clearRect(0, 0, 40, 40);
  assert_equals(px(c, 10, 10), CLEAR);
  assert_equals(px(c, 2, 2), RED);
  c.restore();
  c.fillStyle = '#0f0';
  c.fillRect(0, 0, 5, 5);
  assert_equals(px(c, 2, 2), '0,255,0,255', 'the clip survives restore only down to the saved state');
  c.beginPath();
  c.rect(0, 0, 0, 0);
  c.clip();  // an empty clip clips everything
  c.fillStyle = '#00f';
  c.fillRect(0, 0, 40, 40);
  assert_equals(px(c, 3, 10), RED, 'nothing is drawn through an empty clip');
}, 'clip');

test(function() {
  var p = new Path2D();
  p.rect(0, 0, 10, 10);
  var c = ctx();
  assert_true(c.isPointInPath(p, 5, 5));
  assert_false(c.isPointInPath(p, 15, 5));
  c.scale(2, 2);
  assert_true(c.isPointInPath(p, 15, 5), 'Path2D coordinates are in the user space at the time of the call');
  var q = new Path2D(p);
  q.addPath(p, { e: 20 });
  assert_true(c.isPointInPath(q, 45, 5));
  var svg = new Path2D('M0 0 L10 0 L10 10 Z');
  c.setTransform(1, 0, 0, 1, 0, 0);
  assert_true(c.isPointInPath(svg, 8, 2));
  assert_false(c.isPointInPath(svg, 2, 8));
  var bad = new Path2D('M0 0 L10 10 bogus');
  assert_true(c.isPointInStroke(bad, 5, 5), 'geometry up to the first error is kept');
  assert_throws_js(TypeError, function() { p.addPath({}); });
  assert_throws_js(TypeError, function() { p.addPath(q, { a: 1, m11: 2 }); });
  p.addPath(q, { e: NaN });  // a non-finite matrix: the call does nothing
  var r = new Path2D();
  r.roundRect(0, 0, 10, 10, 2);
  r.arc(5, 5, 2, 0, 3);
  r.ellipse(5, 5, 2, 3, 0, 0, 3);
  assert_class_string(r, 'Path2D');
  c.fillStyle = '#f00';
  c.fill(svg);
  assert_equals(px(c, 8, 2), RED);
  c.stroke(svg);
  c.clip(new Path2D('M0 0 H5 V5 H0 Z'));
  c.clearRect(0, 0, 20, 20);
  assert_equals(px(c, 3, 3), CLEAR);
  assert_equals(px(c, 8, 2), RED, 'outside the clip');
}, 'Path2D');

test(function() {
  var c = ctx();
  c.lineWidth = 6;
  c.beginPath();
  c.moveTo(2, 10);
  c.lineTo(18, 10);
  assert_true(c.isPointInStroke(10, 12));
  assert_false(c.isPointInStroke(10, 15));
  c.lineWidth = 20;
  assert_true(c.isPointInStroke(10, 15));
  c.lineWidth = 2;
  c.setLineDash([2, 2]);
  assert_true(c.isPointInStroke(3, 10));
  assert_false(c.isPointInStroke(5, 10));
}, 'isPointInStroke honours width and dashes');

test(function() {
  var c = ctx();
  c.translate(10, 5);
  var m = c.getTransform();
  assert_true(m instanceof DOMMatrix);
  assert_equals([m.a, m.b, m.c, m.d, m.e, m.f].join(), '1,0,0,1,10,5');
  assert_true(m.is2D);
  c.scale(2, 3);
  m = c.getTransform();
  assert_equals([m.a, m.d, m.e, m.f].join(), '2,3,10,5');
  c.rotate(Math.PI / 2);
  m = c.getTransform();
  assert_approx_equals(m.a, 0, 1e-9);
  assert_approx_equals(m.b, 3, 1e-9);
  assert_approx_equals(m.c, -2, 1e-9);
  c.setTransform(1, 2, 3, 4, 5, 6);
  m = c.getTransform();
  assert_equals([m.a, m.b, m.c, m.d, m.e, m.f].join(), '1,2,3,4,5,6');
  m.a = 99;  // a copy
  assert_equals(c.getTransform().a, 1);
  c.setTransform(new DOMMatrix([2, 0, 0, 2, 1, 1]));
  assert_equals(c.getTransform().a, 2);
  c.setTransform({ a: 3, d: 3 });
  assert_equals(c.getTransform().d, 3);
  c.setTransform();
  assert_true(c.getTransform().isIdentity);
  c.transform(1, 0, 0, 1, 7, 8);
  c.transform(1, 0, 0, 1, 1, 1);
  assert_equals(c.getTransform().e, 8);
  c.resetTransform();
  assert_equals(c.getTransform().e, 0);
  c.translate(NaN, 0);
  c.scale(Infinity, 1);
  c.rotate(NaN);
  c.transform(1, 0, 0, 1, NaN, 0);
  c.setTransform(1, 0, 0, 1, Infinity, 0);
  assert_equals(c.getTransform().e, 0, 'non-finite arguments do nothing');
  assert_throws_js(TypeError, function() { c.setTransform({ a: 1, m11: 2 }); });
  assert_throws_js(TypeError, function() { c.setTransform(1, 2, 3); });
}, 'transformations');

test(function() {
  var c = ctx();
  c.fillStyle = '#f00';
  c.translate(10, 0);
  c.scale(2, 1);
  c.fillRect(0, 5, 5, 5);  // device x 10..20
  assert_equals(px(c, 15, 7), RED);
  assert_equals(px(c, 8, 7), CLEAR);
  c.setTransform(0, 1, -1, 0, 20, 0);  // rotate 90 degrees: user (x, y) -> device (20 - y, x)
  c.clearRect(0, 0, 20, 20);
  c.fillRect(2, 2, 4, 6);  // device x 14..18, y 2..6
  assert_equals(px(c, 16, 4), RED);
  assert_equals(px(c, 4, 4), CLEAR);
}, 'transformed drawing');

test(function() {
  // The current path stays where it was built when the transform changes (it is stored in canvas space).
  var c = ctx(40, 40);
  c.fillStyle = '#f00';
  c.save();
  c.translate(20, 20);
  c.scale(2, 1);
  c.beginPath();
  c.rect(-5, -5, 10, 10);
  c.restore();
  c.fill();
  assert_equals(px(c, 12, 16), RED);
  assert_equals(px(c, 28, 24), RED);
  assert_equals(px(c, 8, 20), CLEAR);
  assert_equals(px(c, 20, 12), CLEAR);
}, 'the path is in canvas space');

test(function() {
  var c = ctx();
  var g = document.createElement('div');
  document.body.appendChild(g);
  c.drawFocusIfNeeded(g);  // not focused: nothing happens
  c.drawFocusIfNeeded(new Path2D('M0 0 L5 5'), g);
  assert_throws_js(TypeError, function() { c.drawFocusIfNeeded({}); });
  g.remove();
}, 'drawFocusIfNeeded');
