// Hand-ported from web-platform-tests/wpt dom/nodes/Node-insertBefore.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var parent = el(), a = el('a'), b = el('b'), c = el('c');
  parent.appendChild(a);
  parent.appendChild(c);
  assert_equals(parent.insertBefore(b, c), b);
  assert_array_equals(Array.from(parent.childNodes), [a, b, c]);
  assert_equals(parent.insertBefore(el('d'), null), parent.lastChild);
  assert_equals(parent.childNodes.length, 4);
}, 'insertBefore inserts before the reference child; null appends');

test(function() {
  var parent = el();
  assert_throws_js(TypeError, function() { parent.insertBefore(null, null); });
  parent.insertBefore(el(), undefined);  // undefined converts to the nullable null: appends
  assert_equals(parent.childNodes.length, 1);
  assert_throws_js(TypeError, function() { parent.insertBefore(el()); });
  assert_throws_js(TypeError, function() { parent.insertBefore(el(), {}); });
}, 'insertBefore argument conversion');

test(function() {
  var parent = el(), other = el();
  assert_throws_dom('NotFoundError', function() { parent.insertBefore(el(), other); });
  assert_throws_dom('NotFoundError', function() { parent.insertBefore(el(), document.createTextNode('x')); });
}, 'insertBefore with a reference child that is not a child throws NotFoundError');

test(function() {
  var parent = el(), a = el(), b = el();
  parent.appendChild(a);
  parent.appendChild(b);
  // inserting a node before itself is a no-op reorder
  parent.insertBefore(a, a);
  assert_array_equals(Array.from(parent.childNodes), [a, b]);
  parent.insertBefore(b, a);
  assert_array_equals(Array.from(parent.childNodes), [b, a]);
  parent.insertBefore(b, null);
  assert_array_equals(Array.from(parent.childNodes), [a, b]);
}, 'insertBefore moves existing children, including the reference child itself');

test(function() {
  var frag = document.createDocumentFragment();
  var x = el('x'), y = el('y'), z = el('z');
  frag.appendChild(x); frag.appendChild(y);
  var parent = el();
  parent.appendChild(z);
  parent.insertBefore(frag, z);
  assert_array_equals(Array.from(parent.childNodes), [x, y, z]);
  assert_equals(frag.firstChild, null);
}, 'insertBefore with a DocumentFragment');

test(function() {
  // Document child restrictions (DOM section 4.2.3 pre-insert, "document" parent)
  var doc = document.implementation.createDocument(null, null);
  var e1 = doc.createElement('a'), e2 = doc.createElement('b');
  doc.appendChild(e1);
  assert_throws_dom('HierarchyRequestError', function() { doc.insertBefore(e2, e1); });
  assert_throws_dom('HierarchyRequestError', function() { doc.insertBefore(doc.createTextNode('x'), e1); });
  var dt = doc.implementation.createDocumentType('html', '', '');
  doc.insertBefore(dt, e1);
  assert_equals(doc.doctype, dt);
  assert_throws_dom('HierarchyRequestError', function() { doc.appendChild(doc.implementation.createDocumentType('x', '', '')); });
  var c = doc.createComment('c');
  doc.appendChild(c);
  assert_throws_dom('HierarchyRequestError', function() { doc.insertBefore(doc.implementation.createDocumentType('y', '', ''), c); });
}, 'insertBefore on a Document enforces element and doctype ordering');
