// Hand-ported from web-platform-tests/wpt dom/nodes/Node-isEqualNode.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var a = el(), b = el();
  assert_true(a.isEqualNode(b));
  assert_false(a.isEqualNode(null));
  assert_false(a.isEqualNode(el('other')));
  assert_true(a.isEqualNode(a));
  assert_throws_js(TypeError, function() { a.isEqualNode(); });
}, 'isEqualNode basics');

test(function() {
  var a = el(), b = el();
  a.setAttribute('x', '1'); b.setAttribute('x', '1');
  assert_true(a.isEqualNode(b));
  b.setAttribute('x', '2');
  assert_false(a.isEqualNode(b));
  b.setAttribute('x', '1'); b.setAttribute('y', '');
  assert_false(a.isEqualNode(b));
  a.setAttribute('y', ''); a.setAttributeNS('urn:q', 'q:z', '1'); b.setAttributeNS('urn:other', 'q:z', '1');
  assert_false(a.isEqualNode(b), 'attribute namespaces matter');
}, 'isEqualNode compares attributes regardless of order');

test(function() {
  var a = el(), b = el();
  a.appendChild(document.createTextNode('t')); b.appendChild(document.createTextNode('t'));
  assert_true(a.isEqualNode(b));
  b.firstChild.data = 'u';
  assert_false(a.isEqualNode(b));
  assert_true(document.createComment('c').isEqualNode(document.createComment('c')));
  assert_false(document.createComment('c').isEqualNode(document.createTextNode('c')));
  assert_true(document.createProcessingInstruction('t', 'd').isEqualNode(document.createProcessingInstruction('t', 'd')));
  assert_false(document.createProcessingInstruction('t', 'd').isEqualNode(document.createProcessingInstruction('u', 'd')));
  var d1 = document.implementation.createDocumentType('a', 'b', 'c'), d2 = document.implementation.createDocumentType('a', 'b', 'c');
  assert_true(d1.isEqualNode(d2));
  assert_false(d1.isEqualNode(document.implementation.createDocumentType('a', 'b', 'd')));
}, 'isEqualNode of children and leaf nodes');
