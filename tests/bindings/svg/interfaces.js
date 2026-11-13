// The SVG interfaces on window: names, inheritance, constants and the instanceof checks real frameworks make
// (Vue's runtime-dom runs `container instanceof SVGElement` with no typeof guard).
var NS = 'http://www.w3.org/2000/svg';
function el(name) { return document.createElementNS(NS, name); }

test(function() {
  ['SVGElement', 'SVGGraphicsElement', 'SVGGeometryElement', 'SVGSVGElement', 'SVGGElement', 'SVGDefsElement',
   'SVGSymbolElement', 'SVGUseElement', 'SVGSwitchElement', 'SVGAElement', 'SVGImageElement', 'SVGForeignObjectElement',
   'SVGRectElement', 'SVGCircleElement', 'SVGEllipseElement', 'SVGLineElement', 'SVGPolylineElement', 'SVGPolygonElement',
   'SVGPathElement', 'SVGTextContentElement', 'SVGTextPositioningElement', 'SVGTextElement', 'SVGTSpanElement',
   'SVGTextPathElement', 'SVGClipPathElement', 'SVGMaskElement', 'SVGPatternElement', 'SVGMarkerElement',
   'SVGGradientElement', 'SVGLinearGradientElement', 'SVGRadialGradientElement', 'SVGStopElement', 'SVGViewElement',
   'SVGFilterElement', 'SVGFEBlendElement', 'SVGFEColorMatrixElement', 'SVGFEComponentTransferElement',
   'SVGComponentTransferFunctionElement', 'SVGFEFuncRElement', 'SVGFEFuncGElement', 'SVGFEFuncBElement', 'SVGFEFuncAElement',
   'SVGFECompositeElement', 'SVGFEConvolveMatrixElement', 'SVGFEDiffuseLightingElement', 'SVGFEDistantLightElement',
   'SVGFEPointLightElement', 'SVGFESpotLightElement', 'SVGFEDisplacementMapElement', 'SVGFEDropShadowElement',
   'SVGFEFloodElement', 'SVGFEGaussianBlurElement', 'SVGFEImageElement', 'SVGFEMergeElement', 'SVGFEMergeNodeElement',
   'SVGFEMorphologyElement', 'SVGFEOffsetElement', 'SVGFESpecularLightingElement', 'SVGFETileElement',
   'SVGFETurbulenceElement', 'SVGStyleElement', 'SVGScriptElement', 'SVGTitleElement', 'SVGDescElement',
   'SVGMetadataElement', 'SVGAnimationElement', 'SVGAnimateElement', 'SVGSetElement', 'SVGAnimateTransformElement',
   'SVGAnimateMotionElement', 'SVGMPathElement'].forEach(function(name) {
    assert_equals(typeof window[name], 'function', name + ' is exposed');
    assert_true(window[name].prototype instanceof Element, name + ' derives from Element');
  });
}, 'every element interface is a global constructor derived from Element');

test(function() {
  ['SVGNumber', 'SVGLength', 'SVGAngle', 'SVGNumberList', 'SVGLengthList', 'SVGStringList', 'SVGPointList',
   'SVGTransform', 'SVGTransformList', 'SVGPreserveAspectRatio', 'SVGUnitTypes', 'SVGAnimatedBoolean',
   'SVGAnimatedEnumeration', 'SVGAnimatedInteger', 'SVGAnimatedNumber', 'SVGAnimatedLength', 'SVGAnimatedAngle',
   'SVGAnimatedString', 'SVGAnimatedRect', 'SVGAnimatedNumberList', 'SVGAnimatedLengthList', 'SVGAnimatedTransformList',
   'SVGAnimatedPreserveAspectRatio'].forEach(function(name) {
    assert_equals(typeof window[name], 'function', name);
  });
  assert_equals(SVGRect, DOMRect);
  assert_equals(SVGPoint, DOMPoint);
  assert_equals(SVGMatrix, DOMMatrix);
}, 'value, list and animated interfaces; SVGRect/SVGPoint/SVGMatrix alias the geometry interfaces');

test(function() {
  assert_equals(Object.getPrototypeOf(SVGElement), Element);
  assert_equals(Object.getPrototypeOf(SVGGraphicsElement), SVGElement);
  assert_equals(Object.getPrototypeOf(SVGGeometryElement), SVGGraphicsElement);
  assert_equals(Object.getPrototypeOf(SVGRectElement), SVGGeometryElement);
  assert_equals(Object.getPrototypeOf(SVGSVGElement), SVGGraphicsElement);
  assert_equals(Object.getPrototypeOf(SVGTSpanElement), SVGTextPositioningElement);
  assert_equals(Object.getPrototypeOf(SVGTextPositioningElement), SVGTextContentElement);
  assert_equals(Object.getPrototypeOf(SVGLinearGradientElement), SVGGradientElement);
  assert_equals(Object.getPrototypeOf(SVGFEFuncRElement), SVGComponentTransferFunctionElement);
  assert_equals(Object.getPrototypeOf(SVGAnimateElement), SVGAnimationElement);
  assert_equals(Object.getPrototypeOf(SVGFEBlendElement), SVGElement);
}, 'prototype chains follow the IDL inheritance');

test(function() {
  assert_equals(SVGLength.SVG_LENGTHTYPE_PX, 5);
  assert_equals(SVGLength.prototype.SVG_LENGTHTYPE_PC, 10);
  assert_equals(SVGAngle.SVG_ANGLETYPE_GRAD, 4);
  assert_equals(SVGTransform.SVG_TRANSFORM_SKEWY, 6);
  assert_equals(SVGPreserveAspectRatio.SVG_PRESERVEASPECTRATIO_XMAXYMAX, 10);
  assert_equals(SVGPreserveAspectRatio.SVG_MEETORSLICE_SLICE, 2);
  assert_equals(SVGUnitTypes.SVG_UNIT_TYPE_OBJECTBOUNDINGBOX, 2);
  assert_equals(SVGMarkerElement.SVG_MARKER_ORIENT_AUTO_START_REVERSE, 3);
  assert_equals(SVGGradientElement.SVG_SPREADMETHOD_REPEAT, 3);
  assert_equals(SVGFEBlendElement.SVG_FEBLEND_MODE_LUMINOSITY, 16);
  assert_equals(SVGFECompositeElement.SVG_FECOMPOSITE_OPERATOR_ARITHMETIC, 6);
  assert_equals(SVGFETurbulenceElement.SVG_TURBULENCE_TYPE_TURBULENCE, 2);
  assert_equals(SVGTextContentElement.LENGTHADJUST_SPACINGANDGLYPHS, 2);
  assert_equals(SVGTextPathElement.TEXTPATH_SIDETYPE_RIGHT, 2);
}, 'interface constants');

test(function() {
  var map = { svg: SVGSVGElement, g: SVGGElement, defs: SVGDefsElement, symbol: SVGSymbolElement, use: SVGUseElement,
    switch: SVGSwitchElement, a: SVGAElement, image: SVGImageElement, foreignObject: SVGForeignObjectElement,
    rect: SVGRectElement, circle: SVGCircleElement, ellipse: SVGEllipseElement, line: SVGLineElement,
    polyline: SVGPolylineElement, polygon: SVGPolygonElement, path: SVGPathElement, text: SVGTextElement,
    tspan: SVGTSpanElement, textPath: SVGTextPathElement, clipPath: SVGClipPathElement, mask: SVGMaskElement,
    pattern: SVGPatternElement, marker: SVGMarkerElement, linearGradient: SVGLinearGradientElement,
    radialGradient: SVGRadialGradientElement, stop: SVGStopElement, view: SVGViewElement, filter: SVGFilterElement,
    feBlend: SVGFEBlendElement, feGaussianBlur: SVGFEGaussianBlurElement, feFuncA: SVGFEFuncAElement,
    style: SVGStyleElement, script: SVGScriptElement, title: SVGTitleElement, desc: SVGDescElement,
    metadata: SVGMetadataElement, animate: SVGAnimateElement, set: SVGSetElement, mpath: SVGMPathElement,
    animateTransform: SVGAnimateTransformElement, animateMotion: SVGAnimateMotionElement };
  for (var name in map) {
    var e = el(name);
    assert_true(e instanceof map[name], name + ' is a ' + map[name].name);
    assert_true(e instanceof SVGElement, name + ' is an SVGElement');
    assert_equals(e.namespaceURI, NS);
    assert_equals(e.localName, name);
  }
  var unknown = el('frobnicate');
  assert_true(unknown instanceof SVGElement);
  assert_equals(Object.getPrototypeOf(unknown), SVGElement.prototype);
}, 'createElementNS creates the concrete interface for every tag, SVGElement for unknown names');

test(function() {
  var d = document.createElement('div');
  d.innerHTML = '<svg width="10" height="10"><g><rect width="1" height="1"/><circle r="2"/><path d="M0 0"/><linearGradient id="g"><stop offset="0"/></linearGradient><foreignObject><div></div></foreignObject></g></svg>';
  var svg = d.firstChild;
  assert_true(svg instanceof SVGSVGElement, 'parser: svg');
  assert_true(svg.firstChild instanceof SVGGElement);
  var g = svg.firstChild;
  assert_true(g.children[0] instanceof SVGRectElement);
  assert_true(g.children[1] instanceof SVGCircleElement);
  assert_true(g.children[2] instanceof SVGPathElement);
  assert_true(g.children[3] instanceof SVGLinearGradientElement);
  assert_true(g.children[3].firstChild instanceof SVGStopElement);
  assert_true(g.children[4] instanceof SVGForeignObjectElement);
  assert_true(g.children[4].firstChild instanceof HTMLDivElement);
  assert_false(g.children[4].firstChild instanceof SVGElement);
  assert_true(d instanceof HTMLElement && !(d instanceof SVGElement));
}, 'the HTML parser creates SVG elements, camel-cased names included');

test(function() {
  // The check Vue 3's resolveRootNamespace performs on its mount container.
  var container = document.createElement('div');
  assert_false(container instanceof SVGElement);
  var svg = el('svg');
  assert_true(svg instanceof SVGElement);
  assert_true(el('foreignObject') instanceof SVGElement);
  assert_false(document.createElement('svg') instanceof SVGElement, 'an HTML-namespace svg element is not an SVGElement');
}, 'instanceof SVGElement distinguishes namespaces (Vue runtime-dom)');
