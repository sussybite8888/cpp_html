// Hand-ported from web-platform-tests/wpt dom/nodes/Node-removeChild.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var parent = el(), child = el('c');
  parent.appendChild(child);
  assert_equals(parent.removeChild(child), child);
  assert_equals(parent.childNodes.length, 0);
  assert_equals(child.parentNode, null);
  assert_equals(child.nextSibling, null);
  assert_equals(child.previousSibling, null);
}, 'removeChild returns the child and detaches it');

test(function() {
  var parent = el();
  assert_throws_js(TypeError, function() { parent.removeChild(null); });
  assert_throws_js(TypeError, function() { parent.removeChild(undefined); });
  assert_throws_js(TypeError, function() { parent.removeChild({}); });
  assert_throws_dom('NotFoundError', function() { parent.removeChild(el()); });
  assert_throws_dom('NotFoundError', function() { parent.removeChild(parent); });
}, 'removeChild argument errors');

test(function() {
  var parent = el(), a = el(), b = el(), c = el();
  parent.appendChild(a); parent.appendChild(b); parent.appendChild(c);
  parent.removeChild(b);
  assert_equals(a.nextSibling, c);
  assert_equals(c.previousSibling, a);
  assert_array_equals(Array.from(parent.childNodes), [a, c]);
  parent.removeChild(a);
  assert_equals(parent.firstChild, c);
  parent.removeChild(c);
  assert_equals(parent.firstChild, null);
  assert_equals(parent.lastChild, null);
}, 'removeChild keeps sibling links consistent');

test(function() {
  // a removed subtree stays intact
  var parent = el(), child = el('c'), grand = el('g');
  child.appendChild(grand);
  parent.appendChild(child);
  parent.removeChild(child);
  assert_equals(child.firstChild, grand);
  assert_equals(grand.parentNode, child);
  assert_equals(grand.getRootNode(), child);
}, 'removeChild leaves the removed subtree intact');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'root');
  var root = doc.documentElement;
  assert_equals(doc.removeChild(root), root);
  assert_equals(doc.documentElement, null);
}, 'removeChild on a Document');
