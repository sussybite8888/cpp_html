// SVG list interfaces (SVG 2 section 4.7): operations, index errors, live write-back, ownership of items, and the
// transform list (SVG 2 section 8.4).
var NS = 'http://www.w3.org/2000/svg';
function el(name, attrs) {
  var e = document.createElementNS(NS, name);
  for (var k in attrs || {}) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var t = el('text', { x: '1 2px 3%' });
  var list = t.x.baseVal;
  assert_true(list instanceof SVGLengthList);
  assert_equals(list.length, 3);
  assert_equals(list.numberOfItems, 3);
  assert_equals(list.getItem(1).value, 2);
  assert_equals(list[2].unitType, SVGLength.SVG_LENGTHTYPE_PERCENTAGE);
  assert_equals(list[3], undefined);
  assert_throws_dom('IndexSizeError', function() { list.getItem(3); });
  assert_throws_dom('IndexSizeError', function() { list.removeItem(5); });
  assert_throws_dom('IndexSizeError', function() { list.replaceItem(el('svg').createSVGLength(), 3); });
  list.removeItem(0);
  assert_equals(t.getAttribute('x'), '2px 3%');
  var len = el('svg').createSVGLength();
  len.valueAsString = '10';
  list.appendItem(len);
  assert_equals(t.getAttribute('x'), '2px 3% 10');
  assert_equals(list.getItem(2), len, 'the appended item is the list item');
  len.value = 11;
  assert_equals(t.getAttribute('x'), '2px 3% 11', 'changing an item writes the attribute');
  list.insertItemBefore(el('svg').createSVGLength(), 0);
  assert_equals(t.getAttribute('x'), '0 2px 3% 11');
  list.insertItemBefore(el('svg').createSVGLength(), 99);
  assert_equals(list.length, 5, 'an index past the end appends');
  list.initialize(len);
  assert_equals(t.getAttribute('x'), '11');
  list.clear();
  assert_equals(t.getAttribute('x'), '');
  assert_equals(list.length, 0);
  assert_throws_dom('IndexSizeError', function() { list[0] = len; }, 'the indexed setter is replaceItem');
}, 'SVGLengthList operations write the attribute back');

test(function() {
  var t = el('text', { x: '1 2' });
  var other = el('text', { x: '9' });
  var item = t.x.baseVal.getItem(0);
  other.x.baseVal.appendItem(item);
  assert_equals(t.x.baseVal.length, 1, 'the item left its previous list');
  assert_equals(t.getAttribute('x'), '2');
  assert_equals(other.getAttribute('x'), '9 1');
  var removed = other.x.baseVal.removeItem(1);
  assert_equals(removed, item);
  removed.value = 100;
  assert_equals(other.getAttribute('x'), '9', 'a removed item is detached from the attribute');
}, 'an item belongs to one list at a time');

test(function() {
  var t = el('text', { x: '1 2' });
  var anim = t.x.animVal;
  assert_equals(anim.length, 2);
  assert_throws_dom('NoModificationAllowedError', function() { anim.appendItem(el('svg').createSVGLength()); });
  assert_throws_dom('NoModificationAllowedError', function() { anim.clear(); });
  assert_throws_dom('NoModificationAllowedError', function() { anim.getItem(0).value = 5; });
  t.setAttribute('x', '7');
  assert_equals(anim.length, 1);
  assert_equals(anim.getItem(0).value, 7);
}, 'animVal lists and their items are read-only and follow the base list');

test(function() {
  var t = el('text', { rotate: '10, 20 30' });
  var list = t.rotate.baseVal;
  assert_true(list instanceof SVGNumberList);
  assert_equals(list.length, 3);
  assert_equals(list.getItem(2).value, 30);
  list.getItem(0).value = 15;
  assert_equals(t.getAttribute('rotate'), '15 20 30');
  var n = el('svg').createSVGNumber();
  n.value = 0.1;
  list.appendItem(n);
  assert_equals(t.getAttribute('rotate'), '15 20 30 0.1');
  t.setAttribute('rotate', '1 x');
  assert_equals(list.length, 0, 'a syntax error empties the list');
  var f = el('feColorMatrix', { values: '1 0 0 0 0' });
  assert_equals(f.values.baseVal.length, 5);
}, 'SVGNumberList');

test(function() {
  var pl = el('polyline', { points: '0,0 10,5 20,0' });
  assert_true(pl.points instanceof SVGPointList);
  assert_equals(pl.points, pl.points);
  assert_equals(pl.points.length, 3);
  assert_equals(pl.points.getItem(1).x, 10);
  assert_equals(pl.animatedPoints.length, 3);
  assert_true(pl.points.getItem(0) instanceof DOMPoint);
  var p = el('svg').createSVGPoint();
  p.x = 3;
  p.y = 4;
  pl.points.appendItem(p);
  assert_equals(pl.getAttribute('points'), '0,0 10,5 20,0 3,4');
  pl.points.removeItem(0);
  assert_equals(pl.getAttribute('points'), '10,5 20,0 3,4');
  pl.setAttribute('points', '1,2 3');
  assert_equals(pl.points.length, 1, 'an odd trailing number is dropped');
  var pg = el('polygon', { points: '0 0 1 1 2 0' });
  assert_equals(pg.points.length, 3);
}, 'SVGPointList reflects the points attribute');

test(function() {
  var g = el('g', { transform: 'translate(10 20) rotate(45 5 5) scale(2) skewX(30)' });
  var list = g.transform.baseVal;
  assert_true(g.transform instanceof SVGAnimatedTransformList);
  assert_true(list instanceof SVGTransformList);
  assert_equals(list.numberOfItems, 4);
  assert_equals(list.getItem(0).type, SVGTransform.SVG_TRANSFORM_TRANSLATE);
  assert_equals(list.getItem(0).matrix.e, 10);
  assert_equals(list.getItem(0).matrix.f, 20);
  assert_equals(list.getItem(1).type, SVGTransform.SVG_TRANSFORM_ROTATE);
  assert_equals(list.getItem(1).angle, 45);
  assert_equals(list.getItem(2).type, SVGTransform.SVG_TRANSFORM_SCALE);
  assert_equals(list.getItem(2).matrix.a, 2);
  assert_equals(list.getItem(3).type, SVGTransform.SVG_TRANSFORM_SKEWX);
  assert_approx_equals(list.getItem(3).angle, 30, 1e-9);
  assert_equals(list.getItem(0).matrix, list.getItem(0).matrix, '[SameObject]');
  list.getItem(0).setTranslate(1, 2);
  assert_equals(g.getAttribute('transform'), 'translate(1 2) rotate(45 5 5) scale(2 2) skewX(30)');
  assert_equals(list.getItem(0).matrix.e, 1, 'the matrix follows the transform');
  list.getItem(2).setRotate(90, 0, 0);
  assert_equals(g.getAttribute('transform').indexOf('rotate(90)') > 0, true);
  list.getItem(3).setSkewY(10);
  list.getItem(1).setScale(3, 4);
  list.getItem(2).setMatrix({ a: 1, b: 2, c: 3, d: 4, e: 5, f: 6 });
  assert_equals(g.getAttribute('transform'), 'translate(1 2) scale(3 4) matrix(1 2 3 4 5 6) skewY(10)');
  var consolidated = list.consolidate();
  assert_equals(list.numberOfItems, 1);
  assert_equals(consolidated.type, SVGTransform.SVG_TRANSFORM_MATRIX);
  assert_equals(g.getAttribute('transform').indexOf('matrix('), 0);
  list.clear();
  assert_equals(list.consolidate(), null);
  var t = list.createSVGTransformFromMatrix({ e: 9 });
  assert_equals(t.matrix.e, 9);
  list.appendItem(t);
  assert_equals(g.getAttribute('transform'), 'matrix(1 0 0 1 9 0)');
  g.setAttribute('transform', 'rotate(10');
  assert_equals(list.numberOfItems, 0, 'an invalid list is an empty list');
  assert_throws_dom('NoModificationAllowedError', function() { g.transform.animVal.clear(); });
  assert_throws_js(TypeError, function() { t.setMatrix({ a: Infinity }); });
}, 'SVGTransformList and SVGTransform');

test(function() {
  var g = el('g', { systemLanguage: 'en, de', requiredExtensions: '' });
  assert_true(g.systemLanguage instanceof SVGStringList);
  assert_equals(g.systemLanguage.length, 2);
  assert_equals(g.systemLanguage.getItem(1), 'de');
  g.systemLanguage.appendItem('fr');
  assert_equals(g.getAttribute('systemLanguage'), 'en,de,fr');
  assert_equals(g.requiredExtensions.length, 0);
  assert_equals(g.systemLanguage[0], 'en');
  g.systemLanguage[0] = 'es';
  assert_equals(g.systemLanguage.getItem(0), 'es');
}, 'SVGStringList (SVGTests)');
