// Hand-ported from web-platform-tests/wpt css/geometry/DOMPoint-001.html, DOMPoint-002.html, DOMRect-001.html, DOMRect-002.html, DOMRectList.html, DOMQuad-001.html, DOMMatrix-001.html, DOMMatrix-002.html, DOMMatrix-003.html, DOMMatrix-attributes.html, DOMMatrix-stringifier.html, structured-serialization-001.html (selected assertions) at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
function near(a, b, msg) { assert_approx_equals(a, b, 1e-9, msg); }

test(function() {
  var p = new DOMPoint();
  assert_equals(p.x, 0); assert_equals(p.y, 0); assert_equals(p.z, 0); assert_equals(p.w, 1);
  p = new DOMPoint(1, 2, 3, 4);
  assert_equals(p.x, 1); assert_equals(p.w, 4);
  p.x = 10; p.w = NaN;
  assert_equals(p.x, 10); assert_true(Number.isNaN(p.w));
  var ro = new DOMPointReadOnly(1, 2);
  ro.x = 5;
  assert_equals(ro.x, 1, 'read-only point ignores assignments (sloppy mode)');
  assert_true(new DOMPoint() instanceof DOMPointReadOnly);
  var f = DOMPoint.fromPoint({x: 5, z: 7});
  assert_equals(f.x, 5); assert_equals(f.y, 0); assert_equals(f.z, 7); assert_equals(f.w, 1);
  assert_equals(DOMPointReadOnly.fromPoint({w: 2}).w, 2);
  assert_equals(new DOMPoint('3').x, 3);
  assert_throws_js(TypeError, function() { new DOMPoint(Symbol()); });
  assert_equals(new DOMPoint(Infinity).x, Infinity, 'unrestricted double');
}, 'DOMPoint');

test(function() {
  var p = new DOMPoint(1, 2, 3, 4);
  var j = p.toJSON();
  assert_equals(JSON.stringify(j), '{"x":1,"y":2,"z":3,"w":4}');
  assert_equals(JSON.stringify(new DOMPoint(0, -0, 1)), '{"x":0,"y":0,"z":1,"w":1}');
  var m = new DOMMatrix([2, 0, 0, 2, 5, 6]);
  var t = new DOMPoint(1, 1).matrixTransform(m);
  assert_equals(t.x, 7); assert_equals(t.y, 8);
  assert_true(t instanceof DOMPoint);
}, 'DOMPoint toJSON and matrixTransform');

test(function() {
  var r = new DOMRect(10, 20, 30, 40);
  assert_equals(r.x, 10); assert_equals(r.left, 10); assert_equals(r.right, 40); assert_equals(r.top, 20); assert_equals(r.bottom, 60);
  r = new DOMRect(10, 20, -30, -40);
  assert_equals(r.left, -20); assert_equals(r.right, 10); assert_equals(r.top, -20); assert_equals(r.bottom, 20);
  r.width = 5;
  assert_equals(r.right, 15);
  assert_equals(JSON.stringify(new DOMRect(1, 2, 3, 4)), '{"x":1,"y":2,"width":3,"height":4,"top":2,"right":4,"bottom":6,"left":1}');
  var f = DOMRect.fromRect({x: 1, width: 5});
  assert_equals(f.x, 1); assert_equals(f.y, 0); assert_equals(f.width, 5); assert_equals(f.height, 0);
  assert_true(DOMRect.fromRect() instanceof DOMRect);
  assert_true(new DOMRect() instanceof DOMRectReadOnly);
  assert_true(Number.isNaN(new DOMRect(NaN, 0, 1, 1).left));
  var ro = new DOMRectReadOnly(1, 2, 3, 4);
  assert_equals(ro.bottom, 6);
  assert_equals(Object.getOwnPropertyDescriptor(DOMRectReadOnly.prototype, 'x').set, undefined);
  assert_equals(typeof Object.getOwnPropertyDescriptor(DOMRect.prototype, 'x').set, 'function');
}, 'DOMRect');

test(function() {
  var q = new DOMQuad({x: 0, y: 0}, {x: 10, y: 0}, {x: 10, y: 5}, {x: 0, y: 5});
  assert_equals(q.p1.x, 0); assert_equals(q.p2.x, 10); assert_equals(q.p3.y, 5);
  assert_true(q.p1 instanceof DOMPoint);
  assert_equals(q.p1, q.p1, 'SameObject');
  var b = q.getBounds();
  assert_true(b instanceof DOMRect);
  assert_equals(b.x, 0); assert_equals(b.width, 10); assert_equals(b.height, 5);
  var fr = DOMQuad.fromRect({x: 1, y: 2, width: 3, height: 4});
  assert_equals(fr.p3.x, 4); assert_equals(fr.p3.y, 6);
  var fq = DOMQuad.fromQuad({p1: {x: 9}});
  assert_equals(fq.p1.x, 9); assert_equals(fq.p2.x, 0);
  assert_equals(JSON.stringify(q), '{"p1":{"x":0,"y":0,"z":0,"w":1},"p2":{"x":10,"y":0,"z":0,"w":1},"p3":{"x":10,"y":5,"z":0,"w":1},"p4":{"x":0,"y":5,"z":0,"w":1}}');
}, 'DOMQuad');

test(function() {
  var m = new DOMMatrix();
  assert_true(m.isIdentity); assert_true(m.is2D);
  assert_equals(m.a, 1); assert_equals(m.d, 1); assert_equals(m.e, 0); assert_equals(m.m44, 1);
  m = new DOMMatrix([1, 2, 3, 4, 5, 6]);
  assert_equals(m.a, 1); assert_equals(m.b, 2); assert_equals(m.c, 3); assert_equals(m.d, 4); assert_equals(m.e, 5); assert_equals(m.f, 6);
  assert_equals(m.m11, 1); assert_equals(m.m12, 2); assert_equals(m.m21, 3); assert_equals(m.m22, 4); assert_equals(m.m41, 5); assert_equals(m.m42, 6);
  assert_true(m.is2D); assert_false(m.isIdentity);
  var m3 = new DOMMatrix(Array.from({length: 16}, function(_, i) { return i + 1; }));
  assert_false(m3.is2D); assert_equals(m3.m13, 3); assert_equals(m3.m44, 16);
  assert_throws_js(TypeError, function() { new DOMMatrix([1, 2, 3]); });
  m.a = 7; assert_equals(m.m11, 7);
  m.m13 = 1; assert_false(m.is2D, 'setting a 3D component clears is2D');
  var ro = new DOMMatrixReadOnly([1, 0, 0, 1, 3, 4]);
  assert_equals(ro.e, 3);
}, 'DOMMatrix construction and attributes');

// DOMMatrix(string) parses a CSS <transform-list> through the hook the css module installs.
test_skip_until('props-effects-animation', function() {
  assert_equals(new DOMMatrix('translate(10px, 20px)').e, 10);
  assert_throws_dom('SyntaxError', function() { new DOMMatrix('bogus(1)'); });
}, 'DOMMatrix from a CSS transform string');

test(function() {
  var m = new DOMMatrix();
  var t = m.translate(10, 20);
  assert_true(t instanceof DOMMatrix); assert_not_equals(t, m);
  assert_equals(t.e, 10); assert_equals(t.f, 20); assert_true(m.isIdentity, 'immutable operations leave the receiver');
  var s = m.scale(2, 3);
  assert_equals(s.a, 2); assert_equals(s.d, 3);
  var r = m.rotate(90);
  near(r.a, 0); near(r.b, 1); near(r.c, -1); near(r.d, 0);
  var sk = m.skewX(45); near(sk.c, 1);
  var mul = new DOMMatrix([2, 0, 0, 2, 0, 0]).multiply(new DOMMatrix([1, 0, 0, 1, 5, 5]));
  assert_equals(mul.e, 10); assert_equals(mul.a, 2);
  var self = new DOMMatrix();
  assert_equals(self.translateSelf(1, 2), self);
  assert_equals(self.e, 1);
  assert_equals(self.scaleSelf(2).a, 2);
  var inv = new DOMMatrix([2, 0, 0, 2, 4, 6]).inverse();
  near(inv.a, 0.5); near(inv.e, -2); near(inv.f, -3);
  var singular = new DOMMatrix([0, 0, 0, 0, 0, 0]).inverse();
  assert_true(Number.isNaN(singular.a)); assert_false(singular.is2D, 'a non-invertible matrix becomes all NaN and 3D');
  var p = new DOMMatrix([2, 0, 0, 2, 0, 0]).transformPoint({x: 1, y: 2});
  assert_equals(p.x, 2); assert_equals(p.y, 4);
  assert_true(m.flipX().a === -1); assert_true(m.flipY().d === -1);
}, 'DOMMatrix operations');

test(function() {
  var m = new DOMMatrix([1, 2, 3, 4, 5, 6]);
  assert_equals(m.toString(), 'matrix(1, 2, 3, 4, 5, 6)');
  assert_equals(String(new DOMMatrix(Array.from({length: 16}, function(_, i) { return i + 1; }))), 'matrix3d(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16)');
  assert_throws_dom('InvalidStateError', function() { String(new DOMMatrix([NaN, 0, 0, 1, 0, 0])); });
  var f32 = m.toFloat32Array(), f64 = m.toFloat64Array();
  assert_true(f32 instanceof Float32Array); assert_true(f64 instanceof Float64Array);
  assert_equals(f64.length, 16); assert_equals(f64[0], 1); assert_equals(f64[12], 5);
  var back = DOMMatrix.fromFloat64Array(f64);
  assert_true(back.is2D === false || back.is2D === true);
  assert_equals(back.e, 5);
  assert_equals(DOMMatrix.fromFloat32Array(new Float32Array([1, 2, 3, 4, 5, 6])).f, 6);
  assert_throws_js(TypeError, function() { DOMMatrix.fromFloat32Array(new Float32Array(3)); });
  var fm = DOMMatrix.fromMatrix({a: 5, f: 7});
  assert_equals(fm.a, 5); assert_equals(fm.f, 7); assert_equals(fm.d, 1);
  assert_throws_js(TypeError, function() { DOMMatrix.fromMatrix({a: 1, m11: 2}); });
  assert_equals(JSON.parse(JSON.stringify(m)).m42, 6);
  assert_equals(JSON.parse(JSON.stringify(m)).is2D, true);
}, 'DOMMatrix stringifier, typed arrays and fromMatrix');

test(function() {
  // HTML structured cloning of [Serializable] geometry objects
  var p = structuredClone(new DOMPoint(1, 2, 3, 4));
  assert_true(p instanceof DOMPoint); assert_equals(p.z, 3); assert_equals(p.w, 4);
  var ro = structuredClone(new DOMPointReadOnly(5, 6));
  assert_true(ro instanceof DOMPointReadOnly); assert_false(ro instanceof DOMPoint); assert_equals(ro.y, 6);
  var r = structuredClone(new DOMRect(1, 2, 3, 4));
  assert_true(r instanceof DOMRect); assert_equals(r.bottom, 6);
  assert_true(structuredClone(new DOMRectReadOnly(1, 2, 3, 4)) instanceof DOMRectReadOnly);
  var m = structuredClone(new DOMMatrix([1, 2, 3, 4, 5, 6]));
  assert_true(m instanceof DOMMatrix); assert_true(m.is2D); assert_equals(m.f, 6);
  var m3 = structuredClone(new DOMMatrix(Array.from({length: 16}, function(_, i) { return i + 1; })));
  assert_false(m3.is2D); assert_equals(m3.m34, 12);
  assert_true(structuredClone(new DOMMatrixReadOnly()) instanceof DOMMatrixReadOnly);
  var q = structuredClone(DOMQuad.fromRect({x: 1, y: 2, width: 3, height: 4}));
  assert_true(q instanceof DOMQuad); assert_equals(q.p3.x, 4); assert_equals(q.p3.y, 6);
  var nested = structuredClone({pts: [new DOMPoint(9, 8)]});
  assert_equals(nested.pts[0].x, 9);
  assert_throws_dom('DataCloneError', function() { structuredClone(new Event('x')); });
}, 'structuredClone of geometry objects');
