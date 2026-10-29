// Hand-ported from web-platform-tests/wpt dom/nodes/Node-compareDocumentPosition.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

var DISCONNECTED = Node.DOCUMENT_POSITION_DISCONNECTED, PRECEDING = Node.DOCUMENT_POSITION_PRECEDING,
    FOLLOWING = Node.DOCUMENT_POSITION_FOLLOWING, CONTAINS = Node.DOCUMENT_POSITION_CONTAINS,
    CONTAINED_BY = Node.DOCUMENT_POSITION_CONTAINED_BY, IMPL = Node.DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC;

test(function() {
  assert_equals(DISCONNECTED, 1); assert_equals(PRECEDING, 2); assert_equals(FOLLOWING, 4);
  assert_equals(CONTAINS, 8); assert_equals(CONTAINED_BY, 16); assert_equals(IMPL, 32);
}, 'The constants');

test(function() {
  var root = el('r'), a = el('a'), b = el('b'), c = el('c');
  root.appendChild(a); root.appendChild(b); a.appendChild(c);
  assert_equals(a.compareDocumentPosition(a), 0);
  assert_equals(a.compareDocumentPosition(b), FOLLOWING);
  assert_equals(b.compareDocumentPosition(a), PRECEDING);
  assert_equals(root.compareDocumentPosition(c), CONTAINED_BY | FOLLOWING);
  assert_equals(c.compareDocumentPosition(root), CONTAINS | PRECEDING);
  assert_equals(c.compareDocumentPosition(b), FOLLOWING);
  assert_equals(b.compareDocumentPosition(c), PRECEDING);
}, 'Connected nodes in one tree');

test(function() {
  var x = el('x'), y = el('y');
  var r1 = x.compareDocumentPosition(y), r2 = y.compareDocumentPosition(x);
  assert_equals(r1 & DISCONNECTED, DISCONNECTED);
  assert_equals(r1 & IMPL, IMPL);
  assert_equals(r2 & DISCONNECTED, DISCONNECTED);
  assert_equals((r1 & (PRECEDING | FOLLOWING)) !== 0, true);
  assert_equals(r1 & (PRECEDING | FOLLOWING), (r2 & PRECEDING) ? FOLLOWING : PRECEDING, 'consistent ordering');
}, 'Nodes in different trees are disconnected with a consistent order');

test(function() {
  var e = el(); e.setAttribute('a', '1'); e.setAttribute('b', '2');
  var a0 = e.attributes[0], a1 = e.attributes[1];
  assert_equals(e.compareDocumentPosition(a0), CONTAINED_BY | FOLLOWING);
  assert_equals(a0.compareDocumentPosition(e), CONTAINS | PRECEDING);
  assert_equals(a0.compareDocumentPosition(a1) & ~IMPL, FOLLOWING);
  assert_equals(a1.compareDocumentPosition(a0) & ~IMPL, PRECEDING);
}, 'Attributes compare against their element');

test(function() {
  assert_throws_js(TypeError, function() { el().compareDocumentPosition(null); });
  assert_throws_js(TypeError, function() { el().compareDocumentPosition(); });
}, 'compareDocumentPosition argument');
