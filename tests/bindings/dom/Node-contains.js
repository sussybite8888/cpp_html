// Hand-ported from web-platform-tests/wpt dom/nodes/Node-contains.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }
// Shadow hosts must be HTML elements (DOM section 4.9). The HTML element classes are bound by html-elements-core; until
// then createElementNS(XHTML, ...) returns null and the helper falls back to a plain element, which dom accepts.
function shadowHost() { return document.createElementNS('http://www.w3.org/1999/xhtml', 'div') || el(); }

test(function() {
  var parent = el(), child = el('c'), grand = el('g'), other = el('o');
  parent.appendChild(child); child.appendChild(grand);
  assert_true(parent.contains(parent), 'a node contains itself');
  assert_true(parent.contains(child));
  assert_true(parent.contains(grand));
  assert_false(child.contains(parent));
  assert_false(parent.contains(other));
  assert_false(parent.contains(null));
  assert_false(parent.contains(undefined));
  assert_throws_js(TypeError, function() { parent.contains({}); });
  assert_throws_js(TypeError, function() { parent.contains(); }, 'contains() requires an argument');
}, 'Node.contains');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'root');
  var t = doc.createTextNode('x'); doc.documentElement.appendChild(t);
  assert_true(doc.contains(t));
  assert_true(doc.contains(doc));
  assert_true(doc.contains(doc.documentElement));
  var detached = doc.createElementNS('urn:x', 'd');
  assert_false(doc.contains(detached));
}, 'Node.contains on a Document');

test(function() {
  var host = shadowHost(), shadow = host.attachShadow({mode: 'open'});
  var inner = el('i'); shadow.appendChild(inner);
  assert_false(host.contains(inner), 'contains is not shadow-including');
  assert_true(shadow.contains(inner));
  assert_false(shadow.contains(host));
}, 'Node.contains does not cross shadow boundaries');
