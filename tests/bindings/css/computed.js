// getComputedStyle() and the resolved-value declarations it returns (CSSOM section 9, 6.6.1 "computed flag").
// Hand-written after web-platform-tests css/cssom/getComputedStyle-*.html and css/cssom/cssstyledeclaration-*.
var host;
setup(function() {
  host = document.createElement('div');
  host.id = 'cs-host';
  document.body.appendChild(host);
});
function el(css, parent) {
  var e = document.createElement('div');
  if (css) e.setAttribute('style', css);
  (parent || host).appendChild(e);
  return e;
}

test(function() {
  var e = el('color: red; width: 10px; margin-left: 2em; font-size: 20px');
  var cs = getComputedStyle(e);
  assert_true(cs instanceof CSSStyleProperties);
  assert_true(cs instanceof CSSStyleDeclaration);
  assert_equals(cs.color, 'rgb(255, 0, 0)');
  assert_equals(cs.width, '10px');
  assert_equals(cs.marginLeft, '40px', 'em resolves to px');
  assert_equals(cs.fontSize, '20px');
  assert_equals(cs.getPropertyValue('margin-left'), '40px');
  assert_equals(cs['margin-left'], '40px');
  assert_equals(cs.display, 'block');
  assert_equals(cs.parentRule, null);
  assert_equals(cs.getPropertyPriority('color'), '');
}, 'resolved values');

test(function() {
  var e = el('width: 10px');
  var cs = getComputedStyle(e);
  assert_equals(cs.width, '10px');
  e.style.width = '30px';
  assert_equals(cs.width, '30px', 'the declaration is live');
  e.style.display = 'none';
  assert_equals(cs.display, 'none');
  var other = getComputedStyle(e);
  assert_true(other !== cs, 'a new object per call');
}, 'the declaration is live');

test(function() {
  var e = el('color: red');
  var cs = getComputedStyle(e);
  assert_throws_dom('NoModificationAllowedError', function() { cs.color = 'blue'; });
  assert_throws_dom('NoModificationAllowedError', function() { cs.cssText = 'color: blue'; });
  assert_throws_dom('NoModificationAllowedError', function() { cs.setProperty('color', 'blue'); });
  assert_throws_dom('NoModificationAllowedError', function() { cs.removeProperty('color'); });
  assert_throws_dom('NoModificationAllowedError', function() { cs.cssFloat = 'left'; });
  assert_equals(cs.color, 'rgb(255, 0, 0)');
}, 'computed declarations are read-only');

test(function() {
  var e = el('color: red; margin: 1px');
  var cs = getComputedStyle(e);
  assert_greater_than(cs.length, 100, 'every longhand is enumerated');
  var names = [];
  for (var i = 0; i < cs.length; i++) names.push(cs[i]);
  assert_true(names.indexOf('color') >= 0);
  assert_true(names.indexOf('margin-top') >= 0);
  assert_true(names.indexOf('margin') < 0, 'shorthands are not enumerated');
  assert_equals(cs.item(0), cs[0]);
  assert_equals(cs.item(cs.length), '');
  assert_equals(cs[cs.length], undefined);
  assert_equals(cs.cssText, '', 'Chrome serializes the computed block to the empty string');
}, 'enumeration');

test(function() {
  var e = el('--my: 10px; --other:  z ');
  var cs = getComputedStyle(e);
  assert_equals(cs.getPropertyValue('--my'), '10px');
  assert_equals(cs.getPropertyValue('--other'), 'z');
  assert_equals(cs.getPropertyValue('--missing'), '');
  var child = el('', e);
  assert_equals(getComputedStyle(child).getPropertyValue('--my'), '10px', 'custom properties inherit');
}, 'custom properties');

test(function() {
  var e = el('font-size: 10px; color: blue; width: 50%');
  var child = el('', e);
  var cs = getComputedStyle(child);
  assert_equals(cs.fontSize, '10px', 'inherited');
  assert_equals(cs.color, 'rgb(0, 0, 255)');
  var detached = document.createElement('div');
  detached.style.color = 'red';
  var ds = getComputedStyle(detached);
  assert_equals(ds.color, '', 'a disconnected element has no computed style');
  assert_equals(ds.length, 0);
  assert_equals(ds.getPropertyValue('width'), '');
}, 'inheritance and disconnected elements');

test(function() {
  var e = el('');
  var s = document.createElement('style');
  s.textContent = '#cs-host > div::before { content: "x"; color: green } #cs-host > div::first-line { color: blue }';
  document.head.appendChild(s);
  var cs = getComputedStyle(e, '::before');
  assert_equals(cs.content, '"x"');
  assert_equals(cs.color, 'rgb(0, 128, 0)');
  assert_equals(getComputedStyle(e, ':before').content, '"x"', 'single-colon legacy form');
  assert_equals(getComputedStyle(e, null).content, 'normal');
  assert_equals(getComputedStyle(e, undefined).content, 'normal');
  assert_equals(getComputedStyle(e, '::first-line').color, 'rgb(0, 0, 255)');
  assert_equals(getComputedStyle(e, '::nonsense').length, 0, 'an invalid pseudo-element gives an empty declaration');
  assert_greater_than(getComputedStyle(e, 'no colon').length, 100, 'an argument without a colon names no pseudo-element (Chrome)');
  assert_equals(getComputedStyle(e, ':hover').length, 0);
  s.remove();
}, 'pseudo-elements');

test(function() {
  assert_throws_js(TypeError, function() { getComputedStyle(); });
  assert_throws_js(TypeError, function() { getComputedStyle(null); });
  assert_throws_js(TypeError, function() { getComputedStyle({}); });
  assert_throws_js(TypeError, function() { getComputedStyle(document); }, 'a Document is not an Element');
  assert_throws_js(TypeError, function() { getComputedStyle(document.createTextNode('x')); });
  assert_equals(typeof getComputedStyle(document.documentElement), 'object');
  assert_equals(getComputedStyle.length, 1);
  assert_equals(window.getComputedStyle, getComputedStyle);
  var d = Object.getOwnPropertyDescriptor(window, 'getComputedStyle');
  assert_true(d.writable); assert_false(d.enumerable) ; assert_true(d.configurable);
}, 'getComputedStyle argument validation');

test(function() {
  var e = el('');
  var iframe = document.createElement('iframe');
  document.body.appendChild(iframe);
  var cs = iframe.contentWindow.getComputedStyle(e);
  assert_equals(cs.display, 'block', 'an element of another document');
  iframe.remove();
}, 'getComputedStyle of the iframe window');

test(function() {
  var e = el('width: 100px');
  var cs = getComputedStyle(e);
  var desc = Object.getOwnPropertyDescriptor(CSSStyleProperties.prototype, 'width');
  assert_equals(desc.get.call(cs), '100px');
  assert_throws_dom('NoModificationAllowedError', function() { desc.set.call(cs, '1px'); });
}, 'attribute accessors apply to computed declarations');
