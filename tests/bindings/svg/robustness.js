// Hostile and malformed input through the SVG DOM must throw the right exception or be ignored, never crash.
var NS = 'http://www.w3.org/2000/svg';
function el(name, attrs) {
  var e = document.createElementNS(NS, name);
  for (var k in attrs || {}) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var svg = el('svg');
  var list = el('text', { x: '1 2' }).x.baseVal;
  assert_throws_js(TypeError, function() { list.appendItem(); });
  assert_throws_js(TypeError, function() { list.appendItem({}); });
  assert_throws_js(TypeError, function() { list.appendItem(svg.createSVGNumber()); }, 'a number is not a length');
  assert_throws_js(TypeError, function() { list.getItem(); });
  assert_throws_dom('IndexSizeError', function() { list.getItem(-1 >>> 0); });
  assert_throws_dom('IndexSizeError', function() { list.insertItemBefore(svg.createSVGLength(), 0) && list.replaceItem(svg.createSVGLength(), 1000000); });
  assert_throws_js(TypeError, function() { svg.createSVGLength().value = NaN; }, 'non-finite floats are rejected');
  assert_throws_js(TypeError, function() { svg.createSVGLength().valueInSpecifiedUnits = Infinity; });
  assert_throws_js(TypeError, function() { svg.createSVGTransform().setTranslate(NaN, 0); });
  assert_throws_js(TypeError, function() { svg.createSVGTransform().setMatrix({ a: 1, m11: 2 }); });
  assert_throws_js(TypeError, function() { svg.createSVGTransform().setRotate(1); }, 'missing arguments');
}, 'bad arguments');

test(function() {
  var values = ['', ' ', '0', '-1', '1e999', 'NaN', '100%', '1 2 3 4 5 6 7 8 9', 'translate(', 'M 1e999 1e-999 z z', '#a', 'auto',
    'xMaxYMax slice slice', '1,,2', '☃', '99999999999999999999', '-0', '.', '1e', 'rotate(1 2)', 'scale(1e308) scale(1e308)'];
  var attrs = ['x', 'y', 'width', 'height', 'cx', 'cy', 'r', 'rx', 'ry', 'd', 'points', 'viewBox', 'preserveAspectRatio', 'transform',
    'href', 'orient', 'offset', 'stdDeviation', 'order', 'values', 'rotate', 'dx', 'systemLanguage', 'markerWidth', 'pathLength'];
  var tags = ['svg', 'g', 'use', 'rect', 'circle', 'ellipse', 'line', 'polyline', 'polygon', 'path', 'text', 'tspan', 'textPath',
    'marker', 'stop', 'linearGradient', 'radialGradient', 'pattern', 'mask', 'filter', 'feGaussianBlur', 'feConvolveMatrix',
    'feColorMatrix', 'feTurbulence', 'image', 'a', 'switch', 'symbol', 'clipPath', 'foreignObject'];
  var seed = 12345;
  function rnd(n) { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; }
  var root = el('svg');
  document.body.appendChild(root);
  tags.forEach(function(tag) {
    var e = el(tag);
    root.appendChild(e);
    for (var i = 0; i < 30; i++) {
      e.setAttribute(attrs[rnd(attrs.length)], values[rnd(values.length)]);
      if (e.getBBox) { e.getBBox(); e.getCTM(); e.getScreenCTM(); e.transform.baseVal.consolidate(); }
      if (e.getTotalLength) { e.getTotalLength(); e.getPointAtLength(1e30); e.isPointInFill({ x: 1, y: 1 }); e.isPointInStroke({ x: 1, y: 1 }); }
      if (e.getNumberOfChars) e.getNumberOfChars();
      // Touch every SameObject attribute getter of the element's interface.
      var proto = Object.getPrototypeOf(e);
      while (proto && proto !== Element.prototype) {
        Object.getOwnPropertyNames(proto).forEach(function(name) {
          var d = Object.getOwnPropertyDescriptor(proto, name);
          if (d && d.get && name !== 'style') { try { var v = d.get.call(e); if (v && v.baseVal) { v.baseVal; v.animVal; } } catch (x) {} }
        });
        proto = Object.getPrototypeOf(proto);
      }
    }
  });
  root.remove();
}, 'randomised attributes on every element type');

test(function() {
  var e = el('rect');
  var w = e.width;
  e = null;
  var l = w.baseVal;
  l.value = 12;
  assert_equals(l.value, 12, 'bindings outlive their element wrapper');
  var anim = w.animVal;
  assert_equals(anim.value, 12);
}, 'animated objects outlive the element wrapper');

test(function() {
  var list = el('polyline').points;
  for (var i = 0; i < 2000; i++) list.appendItem(el('svg').createSVGPoint());
  assert_equals(list.length, 2000);
  list.clear();
  var t = el('g');
  for (var i = 0; i < 200; i++) t.transform.baseVal.appendItem(el('svg').createSVGTransform());
  assert_equals(t.transform.baseVal.consolidate().type, 1);
}, 'large lists');

test(function() {
  var host = document.createElement('div');
  host.innerHTML = '<svg><use id="u" href="#t"/></svg>';
  document.body.appendChild(host);
  var u = host.querySelector('#u');
  var t = el('g');
  t.id = 't';
  for (var i = 0; i < 40; i++) {
    host.firstChild.appendChild(t);
    u.setAttribute('href', i % 2 ? '#t' : '#none');
    t.setAttribute('transform', 'translate(' + i + ')');
    t.remove();
  }
  host.remove();
}, 'use churn: insert, retarget and remove repeatedly');
