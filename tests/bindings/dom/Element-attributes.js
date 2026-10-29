// Hand-ported from web-platform-tests/wpt dom/nodes/Element-hasAttribute.html,Element-getAttribute.html,Element-setAttribute.html,Element-removeAttribute.html,Element-toggleAttribute.html,Element-getAttributeNames.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var e = el();
  assert_false(e.hasAttributes());
  assert_equals(e.getAttribute('a'), null);
  e.setAttribute('a', 'b');
  assert_true(e.hasAttributes());
  assert_true(e.hasAttribute('a'));
  assert_false(e.hasAttribute('b'));
  assert_equals(e.getAttribute('a'), 'b');
  e.setAttribute('a', 'c');
  assert_equals(e.getAttribute('a'), 'c');
  assert_equals(e.attributes.length, 1);
  e.removeAttribute('a');
  assert_equals(e.removeAttribute('a'), undefined);
  assert_false(e.hasAttributes());
}, 'set, get, has and remove');

test(function() {
  var e = el();
  assert_throws_dom('InvalidCharacterError', function() { e.setAttribute('', 'v'); });
  assert_throws_dom('InvalidCharacterError', function() { e.setAttribute('a b', 'v'); });
  assert_throws_dom('InvalidCharacterError', function() { e.setAttribute('a/b', 'v'); });
  assert_throws_dom('InvalidCharacterError', function() { e.setAttribute('a>', 'v'); });
  assert_throws_dom('InvalidCharacterError', function() { e.setAttribute('a=b', 'v'); });
  e.setAttribute('a:b', 'ok');
  e.setAttribute('_x-y.z', 'ok');
  assert_throws_js(TypeError, function() { e.setAttribute('a'); });
  assert_throws_js(TypeError, function() { e.getAttribute(); });
}, 'setAttribute name validation and arity');

test(function() {
  var e = el();
  e.setAttribute('a', 1); assert_equals(e.getAttribute('a'), '1');
  e.setAttribute('a', null); assert_equals(e.getAttribute('a'), 'null');
  e.setAttribute('a', undefined); assert_equals(e.getAttribute('a'), 'undefined');
  e.setAttribute('a', {toString: function() { return 'ts'; }}); assert_equals(e.getAttribute('a'), 'ts');
  assert_throws_js(Error, function() { e.setAttribute('a', {toString: function() { throw new Error('boom'); }}); });
  assert_equals(e.getAttribute('a'), 'ts');
}, 'setAttribute value conversion');

test(function() {
  // XML documents keep the case of attribute names (only HTML elements in HTML documents lowercase)
  var e = el();
  e.setAttribute('FooBar', '1');
  assert_equals(e.attributes[0].name, 'FooBar');
  assert_true(e.hasAttribute('FooBar'));
  assert_false(e.hasAttribute('foobar'));
  e.setAttribute('foobar', '2');
  assert_equals(e.attributes.length, 2);
}, 'attribute names are case-sensitive for non-HTML elements');

test(function() {
  var e = el();
  assert_true(e.toggleAttribute('x'));
  assert_equals(e.getAttribute('x'), '');
  assert_false(e.toggleAttribute('x'));
  assert_false(e.hasAttribute('x'));
  assert_true(e.toggleAttribute('x', true));
  assert_true(e.toggleAttribute('x', true));
  assert_false(e.toggleAttribute('x', false));
  assert_false(e.toggleAttribute('x', false));
  assert_throws_dom('InvalidCharacterError', function() { e.toggleAttribute('', true); });
}, 'toggleAttribute');

test(function() {
  var e = el();
  assert_array_equals(e.getAttributeNames(), []);
  e.setAttribute('b', ''); e.setAttribute('a', ''); e.setAttributeNS('urn:q', 'q:c', '');
  assert_array_equals(e.getAttributeNames(), ['b', 'a', 'q:c']);
  var names = e.getAttributeNames(); names.push('z');
  assert_array_equals(e.getAttributeNames(), ['b', 'a', 'q:c'], 'a fresh array every call');
}, 'getAttributeNames preserves order');
