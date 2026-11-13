// SVGAnimated* objects are live bindings of an attribute (SVG 2 section 4.2): baseVal follows the attribute and
// writes to it serialise the attribute; animVal mirrors baseVal and is read-only.
var NS = 'http://www.w3.org/2000/svg';
function el(name, attrs) {
  var e = document.createElementNS(NS, name);
  for (var k in attrs || {}) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var r = el('rect', { x: '5', y: '6', width: '20', height: '10' });
  assert_true(r.x instanceof SVGAnimatedLength);
  assert_equals(r.x, r.x, '[SameObject]');
  assert_equals(r.x.baseVal, r.x.baseVal, '[SameObject] baseVal');
  assert_true(r.x.baseVal instanceof SVGLength);
  assert_equals(r.x.baseVal.value, 5);
  assert_equals(r.width.baseVal.valueAsString, '20');
  assert_equals(r.x.baseVal.unitType, SVGLength.SVG_LENGTHTYPE_NUMBER);
  assert_equals(r.rx.baseVal.value, 0, 'absent attribute: default 0');
}, 'lengths read the attribute');

test(function() {
  var r = el('rect', { x: '5' });
  var x = r.x;
  var base = x.baseVal;
  r.setAttribute('x', '12.5px');
  assert_equals(base.value, 12.5, 'the same baseVal object follows the attribute');
  assert_equals(base.unitType, SVGLength.SVG_LENGTHTYPE_PX);
  r.removeAttribute('x');
  assert_equals(base.value, 0);
  base.value = 30;
  assert_equals(r.getAttribute('x'), '30');
  base.valueAsString = '2in';
  assert_equals(r.getAttribute('x'), '2in');
  assert_equals(base.value, 192);
  base.newValueSpecifiedUnits(SVGLength.SVG_LENGTHTYPE_PERCENTAGE, 50);
  assert_equals(r.getAttribute('x'), '50%');
  base.convertToSpecifiedUnits(SVGLength.SVG_LENGTHTYPE_PX);
}, 'baseVal is live in both directions');

test(function() {
  var r = el('rect', { x: '5' });
  assert_equals(r.x.animVal.value, 5);
  assert_not_equals(r.x.animVal, r.x.baseVal);
  assert_throws_dom('NoModificationAllowedError', function() { r.x.animVal.value = 1; });
  assert_throws_dom('NoModificationAllowedError', function() { r.x.animVal.valueAsString = '3'; });
  r.setAttribute('x', '9');
  assert_equals(r.x.animVal.value, 9, 'animVal follows baseVal when not animated');
  assert_throws_dom('SyntaxError', function() { r.x.baseVal.valueAsString = 'bogus'; });
  assert_throws_dom('NotSupportedError', function() { r.x.baseVal.newValueSpecifiedUnits(99, 1); });
}, 'animVal is read-only; invalid lengths throw');

test(function() {
  var c = el('circle', { cx: '1', cy: '2', r: '3' });
  assert_equals(c.cx.baseVal.value + c.cy.baseVal.value + c.r.baseVal.value, 6);
  var e = el('ellipse', { rx: '4', ry: '5' });
  assert_equals(e.rx.baseVal.value * e.ry.baseVal.value, 20);
  var l = el('line', { x1: '1', y1: '2', x2: '3', y2: '4' });
  assert_equals([l.x1, l.y1, l.x2, l.y2].map(function(a) { return a.baseVal.value; }).join(), '1,2,3,4');
}, 'shape geometry attributes');

test(function() {
  var svg = el('svg');
  assert_equals(svg.width.baseVal.valueAsString, '100%');
  assert_equals(svg.width.baseVal.unitType, SVGLength.SVG_LENGTHTYPE_PERCENTAGE);
  svg.setAttribute('width', '300');
  svg.setAttribute('height', '150');
  svg.setAttribute('viewBox', '0 0 600 300');
  assert_equals(svg.viewBox.baseVal.width, 600);
  assert_equals(svg.viewBox.baseVal.height, 300);
  assert_true(svg.viewBox.baseVal instanceof DOMRect);
  svg.setAttribute('viewBox', 'garbage');
  assert_equals(svg.viewBox.baseVal.width, 0, 'invalid viewBox reads as 0 0 0 0');
  svg.removeAttribute('viewBox');
  assert_equals(svg.viewBox.baseVal.width, 0);
}, 'svg width/height/viewBox');

test(function() {
  var svg = el('svg');
  var par = svg.preserveAspectRatio;
  assert_equals(par.baseVal.align, SVGPreserveAspectRatio.SVG_PRESERVEASPECTRATIO_XMIDYMID);
  assert_equals(par.baseVal.meetOrSlice, SVGPreserveAspectRatio.SVG_MEETORSLICE_MEET);
  svg.setAttribute('preserveAspectRatio', 'xMinYMax slice');
  assert_equals(par.baseVal.align, SVGPreserveAspectRatio.SVG_PRESERVEASPECTRATIO_XMINYMAX);
  assert_equals(par.baseVal.meetOrSlice, SVGPreserveAspectRatio.SVG_MEETORSLICE_SLICE);
  par.baseVal.align = SVGPreserveAspectRatio.SVG_PRESERVEASPECTRATIO_NONE;
  assert_equals(svg.getAttribute('preserveAspectRatio'), 'none slice');
  par.baseVal.meetOrSlice = SVGPreserveAspectRatio.SVG_MEETORSLICE_MEET;
  assert_equals(svg.getAttribute('preserveAspectRatio'), 'none');
  assert_throws_js(TypeError, function() { par.baseVal.align = 0; });
  assert_throws_dom('NoModificationAllowedError', function() { par.animVal.align = 3; });
}, 'preserveAspectRatio');

test(function() {
  var g = el('linearGradient');
  var u = g.gradientUnits;
  assert_true(u instanceof SVGAnimatedEnumeration);
  assert_equals(u.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_OBJECTBOUNDINGBOX, 'default');
  g.setAttribute('gradientUnits', 'userSpaceOnUse');
  assert_equals(u.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_USERSPACEONUSE);
  g.setAttribute('gradientUnits', 'nonsense');
  assert_equals(u.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_OBJECTBOUNDINGBOX, 'invalid falls back to the default');
  u.baseVal = SVGUnitTypes.SVG_UNIT_TYPE_USERSPACEONUSE;
  assert_equals(g.getAttribute('gradientUnits'), 'userSpaceOnUse');
  assert_throws_js(TypeError, function() { u.baseVal = 0; });
  assert_throws_js(TypeError, function() { u.baseVal = 3; });
  assert_equals(g.spreadMethod.baseVal, SVGGradientElement.SVG_SPREADMETHOD_PAD);
  g.setAttribute('spreadMethod', 'reflect');
  assert_equals(g.spreadMethod.baseVal, SVGGradientElement.SVG_SPREADMETHOD_REFLECT);
  assert_equals(g.x1.baseVal.valueAsString, '0%');
  assert_equals(g.x2.baseVal.valueAsString, '100%');
  var rg = el('radialGradient');
  assert_equals(rg.r.baseVal.valueAsString, '50%');
  assert_equals(rg.fr.baseVal.valueAsString, '0%');
}, 'enumerations and element-specific defaults');

test(function() {
  var s = el('stop', { offset: '50%' });
  assert_equals(s.offset.baseVal, 0.5);
  s.setAttribute('offset', '0.25');
  assert_equals(s.offset.baseVal, 0.25);
  s.offset.baseVal = 0.75;
  assert_equals(s.getAttribute('offset'), '0.75');
  var o = el('feGaussianBlur', { stdDeviation: '2 3' });
  assert_equals(o.stdDeviationX.baseVal, 2);
  assert_equals(o.stdDeviationY.baseVal, 3);
  o.setAttribute('stdDeviation', '4');
  assert_equals(o.stdDeviationY.baseVal, 4, 'one number sets both');
  o.stdDeviationX.baseVal = 7;
  assert_equals(o.getAttribute('stdDeviation'), '7 4');
  o.setStdDeviation(1, 2);
  assert_equals(o.getAttribute('stdDeviation'), '1 2');
  assert_equals(o.stdDeviationX.baseVal, 1);
  assert_equals(o.in1.baseVal, '');
  o.in1.baseVal = 'SourceAlpha';
  assert_equals(o.getAttribute('in'), 'SourceAlpha');
  var t = el('feTurbulence', { numOctaves: '3', baseFrequency: '0.05' });
  assert_equals(t.numOctaves.baseVal, 3);
  assert_equals(t.baseFrequencyY.baseVal, 0.05);
  var c = el('feConvolveMatrix', { order: '3', preserveAlpha: 'true' });
  assert_equals(c.orderX.baseVal, 3);
  assert_equals(c.orderY.baseVal, 3);
  assert_equals(c.preserveAlpha.baseVal, true);
  c.preserveAlpha.baseVal = false;
  assert_equals(c.getAttribute('preserveAlpha'), 'false');
}, 'number, integer, boolean, string and number-optional-number bindings');

test(function() {
  var a = el('a', { href: '#x' });
  assert_equals(a.href.baseVal, '#x');
  a.href.baseVal = '#y';
  assert_equals(a.getAttribute('href'), '#y');
  var u = el('use');
  u.setAttributeNS('http://www.w3.org/1999/xlink', 'xlink:href', '#z');
  assert_equals(u.href.baseVal, '#z', 'xlink:href is read when href is absent');
  u.setAttribute('href', '#w');
  assert_equals(u.href.baseVal, '#w', 'href wins');
  var g = el('g', { class: 'a b' });
  assert_equals(g.className.baseVal, 'a b');
  g.className.baseVal = 'c';
  assert_equals(g.getAttribute('class'), 'c');
  assert_equals(g.className, g.className);
}, 'href (with the xlink fallback) and className');

test(function() {
  var m = el('marker');
  assert_equals(m.markerWidth.baseVal.value, 3);
  assert_equals(m.markerHeight.baseVal.value, 3);
  assert_equals(m.markerUnits.baseVal, SVGMarkerElement.SVG_MARKERUNITS_STROKEWIDTH);
  assert_equals(m.orientType.baseVal, SVGMarkerElement.SVG_MARKER_ORIENT_ANGLE);
  m.setAttribute('orient', 'auto');
  assert_equals(m.orientType.baseVal, SVGMarkerElement.SVG_MARKER_ORIENT_AUTO);
  assert_equals(m.orient, 'auto');
  m.setAttribute('orient', 'auto-start-reverse');
  assert_equals(m.orientType.baseVal, SVGMarkerElement.SVG_MARKER_ORIENT_AUTO_START_REVERSE);
  m.setAttribute('orient', '45deg');
  assert_equals(m.orientAngle.baseVal.value, 45);
  assert_equals(m.orientAngle.baseVal.unitType, SVGAngle.SVG_ANGLETYPE_DEG);
  m.setOrientToAuto();
  assert_equals(m.getAttribute('orient'), 'auto');
  var angle = el('svg').createSVGAngle();
  angle.value = 90;
  m.setOrientToAngle(angle);
  assert_equals(m.getAttribute('orient'), '90');
  m.orientAngle.baseVal.value = 30;
  assert_equals(m.getAttribute('orient'), '30');
}, 'marker orient');

test(function() {
  var ids = {};
  var t = el('text', { x: '1 2 3', dy: '4,5', rotate: '10 20' });
  assert_equals(t.x.baseVal.length, 3);
  assert_equals(t.x.baseVal.getItem(1).value, 2);
  assert_equals(t.dy.baseVal.numberOfItems, 2);
  assert_equals(t.rotate.baseVal.getItem(1).value, 20);
  assert_equals(t.textLength.baseVal.value, 0);
  assert_equals(t.lengthAdjust.baseVal, SVGTextContentElement.LENGTHADJUST_SPACING);
  var tp = el('textPath');
  assert_equals(tp.method.baseVal, SVGTextPathElement.TEXTPATH_METHODTYPE_ALIGN);
  assert_equals(tp.side.baseVal, SVGTextPathElement.TEXTPATH_SIDETYPE_LEFT);
}, 'text positioning lists and textPath enumerations');

test(function() {
  var m = el('mask'), f = el('filter'), p = el('pattern'), c = el('clipPath');
  assert_equals(m.x.baseVal.valueAsString, '-10%');
  assert_equals(m.width.baseVal.valueAsString, '120%');
  assert_equals(m.maskUnits.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_OBJECTBOUNDINGBOX);
  assert_equals(m.maskContentUnits.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_USERSPACEONUSE);
  assert_equals(f.filterUnits.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_OBJECTBOUNDINGBOX);
  assert_equals(f.primitiveUnits.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_USERSPACEONUSE);
  assert_equals(p.patternUnits.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_OBJECTBOUNDINGBOX);
  assert_equals(c.clipPathUnits.baseVal, SVGUnitTypes.SVG_UNIT_TYPE_USERSPACEONUSE);
  c.setAttribute('transform', 'scale(2)');
  assert_equals(c.transform.baseVal.getItem(0).type, SVGTransform.SVG_TRANSFORM_SCALE);
  var fe = el('feBlend');
  assert_equals(fe.mode.baseVal, SVGFEBlendElement.SVG_FEBLEND_MODE_NORMAL);
  fe.setAttribute('mode', 'screen');
  assert_equals(fe.mode.baseVal, SVGFEBlendElement.SVG_FEBLEND_MODE_SCREEN);
  assert_equals(fe.x.baseVal.valueAsString, '0%');
  assert_equals(fe.width.baseVal.valueAsString, '100%');
  var ct = el('feFuncR');
  assert_equals(ct.slope.baseVal, 1);
  assert_equals(ct.type.baseVal, SVGComponentTransferFunctionElement.SVG_FECOMPONENTTRANSFER_TYPE_IDENTITY);
}, 'resource element defaults (mask, filter, pattern, clipPath, fe*)');

test(function() {
  var svg = el('svg');
  var n = svg.createSVGNumber(), l = svg.createSVGLength(), a = svg.createSVGAngle();
  assert_true(n instanceof SVGNumber);
  assert_equals(n.value, 0);
  n.value = 2.5;
  assert_equals(n.value, 2.5);
  assert_true(l instanceof SVGLength);
  assert_equals(l.unitType, SVGLength.SVG_LENGTHTYPE_NUMBER);
  l.valueAsString = '1in';
  assert_equals(l.value, 96);
  l.convertToSpecifiedUnits(SVGLength.SVG_LENGTHTYPE_MM);
  assert_approx_equals(l.valueInSpecifiedUnits, 25.4, 1e-9);
  assert_true(a instanceof SVGAngle);
  a.valueAsString = '180deg';
  a.convertToSpecifiedUnits(SVGAngle.SVG_ANGLETYPE_RAD);
  assert_approx_equals(a.valueInSpecifiedUnits, Math.PI, 1e-6);
  assert_equals(a.valueAsString, '3.14159rad');
  a.value = 90;
  assert_equals(a.value, 90);
  assert_true(svg.createSVGPoint() instanceof DOMPoint);
  assert_true(svg.createSVGRect() instanceof DOMRect);
  assert_true(svg.createSVGMatrix() instanceof DOMMatrix);
  assert_true(svg.createSVGTransform() instanceof SVGTransform);
  var t = svg.createSVGTransformFromMatrix({ a: 2, d: 2, e: 5 });
  assert_equals(t.type, SVGTransform.SVG_TRANSFORM_MATRIX);
  assert_equals(t.matrix.a, 2);
  assert_equals(t.matrix.e, 5);
}, 'value types and the createSVG* factories');
