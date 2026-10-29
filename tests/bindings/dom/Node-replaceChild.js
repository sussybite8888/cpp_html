// Hand-ported from web-platform-tests/wpt dom/nodes/Node-replaceChild.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var parent = el(), a = el('a'), b = el('b'), c = el('c');
  parent.appendChild(a); parent.appendChild(b);
  assert_equals(parent.replaceChild(c, a), a);
  assert_array_equals(Array.from(parent.childNodes), [c, b]);
  assert_equals(a.parentNode, null);
  // replacing a child with itself
  assert_equals(parent.replaceChild(c, c), c);
  assert_array_equals(Array.from(parent.childNodes), [c, b]);
  // replacing with a following sibling
  assert_equals(parent.replaceChild(b, c), c);
  assert_array_equals(Array.from(parent.childNodes), [b]);
}, 'replaceChild replaces and returns the old child');

test(function() {
  var parent = el();
  assert_throws_js(TypeError, function() { parent.replaceChild(null, el()); });
  assert_throws_js(TypeError, function() { parent.replaceChild(el(), null); });
  assert_throws_js(TypeError, function() { parent.replaceChild(el()); });
  assert_throws_dom('NotFoundError', function() { parent.replaceChild(el(), el()); });
  assert_throws_dom('HierarchyRequestError', function() { parent.replaceChild(parent, el()); });
}, 'replaceChild argument errors');

test(function() {
  var parent = el(), a = el(), inner = el();
  parent.appendChild(a);
  a.appendChild(inner);
  assert_throws_dom('HierarchyRequestError', function() { inner.replaceChild(parent, el()); });
  inner.appendChild(el('z'));
  assert_throws_dom('HierarchyRequestError', function() { inner.replaceChild(parent, inner.firstChild); });
}, 'replaceChild with an inclusive ancestor throws HierarchyRequestError');

test(function() {
  var frag = document.createDocumentFragment();
  var x = el('x'), y = el('y');
  frag.appendChild(x); frag.appendChild(y);
  var parent = el(), old = el('old'), tail = el('tail');
  parent.appendChild(old); parent.appendChild(tail);
  parent.replaceChild(frag, old);
  assert_array_equals(Array.from(parent.childNodes), [x, y, tail]);
}, 'replaceChild with a DocumentFragment');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'a');
  var old = doc.documentElement;
  var b = doc.createElementNS('urn:x', 'b');
  doc.replaceChild(b, old);
  assert_equals(doc.documentElement, b);
  assert_throws_dom('HierarchyRequestError', function() { doc.replaceChild(doc.createTextNode('t'), b); });
  var c = doc.createComment('x');
  doc.appendChild(c);
  assert_throws_dom('HierarchyRequestError', function() { doc.replaceChild(doc.createElementNS('urn:x', 'e'), c); });
}, 'replaceChild on a Document keeps a single element child');
