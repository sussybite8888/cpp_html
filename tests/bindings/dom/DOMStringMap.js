// Hand-ported from web-platform-tests/wpt html/dom/elements/global-attributes/dataset.html (DOMStringMap named properties), dom/nodes/Element-dataset at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

// element.dataset is HTMLElement.dataset, which html-elements-core binds; DOMStringMap itself is bound here.
var XHTML = 'http://www.w3.org/1999/xhtml';

test(function() {
  assert_equals(typeof DOMStringMap, 'function');
  assert_throws_js(TypeError, function() { new DOMStringMap(); });
  assert_equals(Object.prototype.toString.call(DOMStringMap.prototype), '[object DOMStringMap]');
}, 'DOMStringMap interface object');

test_skip_until('html-elements-core', function() {
  var d = document.createElementNS(XHTML, 'div');
  var map = d.dataset;
  assert_true(map instanceof DOMStringMap);
  assert_equals(map, d.dataset, 'SameObject');
  d.setAttribute('data-foo-bar', 'v1');
  d.setAttribute('data-x', '');
  d.setAttribute('plain', 'no');
  assert_equals(map.fooBar, 'v1');
  assert_equals(map.x, '');
  assert_equals(map.plain, undefined);
  assert_array_equals(Object.getOwnPropertyNames(map), ['fooBar', 'x']);
  map.newThing = 5;
  assert_equals(d.getAttribute('data-new-thing'), '5');
  delete map.fooBar;
  assert_false(d.hasAttribute('data-foo-bar'));
  assert_true('x' in map); assert_false('fooBar' in map);
  assert_throws_dom('SyntaxError', function() { map['a-b'] = 'x'; }, 'a hyphen followed by a lowercase letter cannot round-trip');
  d.setAttribute('data-UPPER', 'u');
  assert_equals(map.UPPER, undefined, 'attribute names with uppercase letters (HTML elements lowercase them) are not exposed');
}, 'DOMStringMap named properties over data-* attributes');
