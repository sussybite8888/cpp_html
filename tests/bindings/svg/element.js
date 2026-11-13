// SVGElement members shared with HTMLElement through HTMLOrSVGElement and GlobalEventHandlers, presentation
// attributes, conditional processing and the element-specific members that are not attribute reflection.
var NS = 'http://www.w3.org/2000/svg';
function el(name, attrs) {
  var e = document.createElementNS(NS, name);
  for (var k in attrs || {}) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var r = el('rect');
  r.dataset.fooBar = 'x';
  assert_equals(r.getAttribute('data-foo-bar'), 'x');
  assert_equals(r.dataset.fooBar, 'x');
  assert_equals(r.dataset, r.dataset);
  assert_equals(r.tabIndex, -1);
  r.tabIndex = 3;
  assert_equals(r.getAttribute('tabindex'), '3');
  assert_equals(r.tabIndex, 3);
  r.autofocus = true;
  assert_true(r.hasAttribute('autofocus'));
  r.nonce = 'abc';
  assert_equals(r.nonce, 'abc');
  assert_equals(typeof r.focus, 'function');
  assert_equals(typeof r.blur, 'function');
  assert_equals(typeof r.style, 'object');
  assert_true(r.style instanceof CSSStyleDeclaration);
  assert_equals(r.style, r.style);
}, 'dataset, tabIndex, autofocus, nonce and style');

test(function() {
  var calls = [];
  var r = el('rect');
  r.onclick = function(e) { calls.push('prop:' + e.type); };
  r.dispatchEvent(new MouseEvent('click'));
  assert_equals(calls.join(), 'prop:click');
  r.onclick = null;
  r.dispatchEvent(new MouseEvent('click'));
  assert_equals(calls.length, 1);
  assert_equals(r.onclick, null);
  var s = el('svg');
  s.onload = function() { calls.push('load'); };
  s.dispatchEvent(new Event('load'));
  assert_equals(calls.pop(), 'load');
  assert_equals(s.onhashchange, null, 'WindowEventHandlers on the svg element');
  s.onhashchange = function() {};
  assert_equals(typeof s.onhashchange, 'function');
  assert_equals(el('g').onhashchange, undefined, 'only svg has the window handlers');
}, 'event handler properties');

test(function() {
  var calls = 0;
  window.__svgHandlerCalls = function() { calls++; };
  var d = document.createElement('div');
  d.innerHTML = '<svg><rect id="r" onclick="window.__svgHandlerCalls()" width="1" height="1"/></svg>';
  var r = d.querySelector('#r');
  assert_equals(typeof r.onclick, 'function', 'the content attribute compiles to a handler');
  r.dispatchEvent(new MouseEvent('click'));
  assert_equals(calls, 1);
  r.removeAttribute('onclick');
  assert_equals(r.onclick, null);
}, 'event handler content attributes');

test(function() {
  var s = el('svg');
  var g = el('g', { tabindex: '0' });
  s.appendChild(g);
  document.body.appendChild(s);
  g.focus();
  assert_equals(document.activeElement === g || document.activeElement === document.body, true);
  g.blur();
  s.remove();
}, 'focus() and blur() do not throw on SVG elements');

test(function() {
  var sw = el('switch');
  var a = el('rect', { systemLanguage: 'de' });
  var b = el('rect', { systemLanguage: 'en' });
  var c = el('rect');
  sw.appendChild(a); sw.appendChild(b); sw.appendChild(c);
  var r = el('rect');
  r.setAttribute('requiredExtensions', 'http://example.com/ext');
  assert_equals(r.requiredExtensions.length, 1);
  assert_equals(sw.children.length, 3);
}, 'conditional processing attributes');

test(function() {
  var a = el('a', { href: 'https://example.com/x', target: '_blank', rel: 'noopener', download: 'f', ping: 'p' });
  assert_equals(a.target.baseVal, '_blank');
  a.target.baseVal = '_self';
  assert_equals(a.getAttribute('target'), '_self');
  assert_equals(a.rel, 'noopener');
  assert_true(a.relList instanceof DOMTokenList);
  assert_true(a.relList.contains('noopener'));
  assert_equals(a.relList, a.relList);
  assert_equals(a.download, 'f');
  assert_equals(a.ping, 'p');
  a.referrerPolicy = 'origin';
  assert_equals(a.referrerPolicy, 'origin');
  a.referrerPolicy = 'bogus';
  assert_equals(a.referrerPolicy, '');
  assert_equals(a.tabIndex, 0, 'a link is focusable');
  assert_equals(el('a').tabIndex, -1);
}, 'SVGAElement');

test(function() {
  var i = el('image');
  assert_equals(i.crossOrigin, null);
  i.crossOrigin = 'use-credentials';
  assert_equals(i.getAttribute('crossorigin'), 'use-credentials');
  i.crossOrigin = 'x';
  assert_equals(i.crossOrigin, 'anonymous');
  i.crossOrigin = null;
  assert_false(i.hasAttribute('crossorigin'));
  assert_equals(i.preserveAspectRatio.baseVal.align, 6);
  assert_equals(i.width.baseVal.value, 0);
  var s = el('style');
  assert_equals(s.type, '');
  s.type = 'text/css';
  assert_equals(s.getAttribute('type'), 'text/css');
  s.media = 'print';
  assert_equals(s.media, 'print');
  s.disabled = true;
  assert_equals(s.disabled, true);
  var sc = el('script');
  sc.type = 'module';
  assert_equals(sc.getAttribute('type'), 'module');
}, 'image, style and script members');

test(function() {
  var e = el('rect');
  assert_equals(Object.prototype.toString.call(e), '[object SVGRectElement]');
  assert_equals(e.style.cssText, '');
  e.setAttribute('style', 'opacity: 0.5');
  assert_equals(e.style.cssText.indexOf('opacity') >= 0, true);
  var clone = e.cloneNode(true);
  assert_true(clone instanceof SVGRectElement);
  assert_equals(clone.getAttribute('style'), 'opacity: 0.5');
  var imported = document.importNode(e, true);
  assert_true(imported instanceof SVGRectElement);
}, 'cloning and importing preserve the interface');
