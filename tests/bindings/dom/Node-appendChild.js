// Hand-ported from web-platform-tests/wpt dom/nodes/Node-appendChild.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  // "Calling appendChild with a non-Node argument must throw TypeError"
  var parent = el();
  assert_throws_js(TypeError, function() { parent.appendChild(null); });
  assert_throws_js(TypeError, function() { parent.appendChild(undefined); });
  assert_throws_js(TypeError, function() { parent.appendChild({a: 'b'}); });
  assert_throws_js(TypeError, function() { parent.appendChild(); });
}, 'Passing a non-Node argument to appendChild must throw TypeError');

test(function() {
  var parent = el(), child = el('span');
  assert_equals(parent.appendChild(child), child);
  assert_equals(parent.firstChild, child);
  assert_equals(parent.lastChild, child);
  assert_equals(child.parentNode, parent);
  assert_equals(child.parentElement, parent);
}, 'appendChild returns the appended node and links it');

test(function() {
  // Node-appendChild.html "Appending a document to an element" etc.: HierarchyRequestError cases
  var doc = document.implementation.createHTMLDocument('x');
  var parent = el();
  assert_throws_dom('HierarchyRequestError', function() { parent.appendChild(doc); });
  assert_throws_dom('HierarchyRequestError', function() { parent.appendChild(parent); });
  var child = el();
  parent.appendChild(child);
  assert_throws_dom('HierarchyRequestError', function() { child.appendChild(parent); });
  var text = document.createTextNode('t');
  assert_throws_dom('HierarchyRequestError', function() { text.appendChild(el()); });
  assert_throws_dom('HierarchyRequestError', function() { document.appendChild(text); });
}, 'appendChild enforces the pre-insertion validity checks (DOM section 4.2.3)');

test(function() {
  // appending an already-parented node moves it
  var a = el(), b = el(), c = el();
  a.appendChild(c);
  b.appendChild(c);
  assert_equals(a.childNodes.length, 0);
  assert_equals(b.childNodes.length, 1);
  assert_equals(c.parentNode, b);
  // re-appending the last child leaves it last
  var d = el();
  b.appendChild(d);
  b.appendChild(c);
  assert_array_equals(Array.from(b.childNodes), [d, c]);
}, 'appendChild moves a node between parents');

test(function() {
  // DocumentFragment children are inserted, the fragment is emptied
  var frag = document.createDocumentFragment();
  var x = el('x'), y = el('y');
  frag.appendChild(x);
  frag.appendChild(y);
  var parent = el();
  assert_equals(parent.appendChild(frag), frag);
  assert_equals(frag.childNodes.length, 0);
  assert_array_equals(Array.from(parent.childNodes), [x, y]);
}, 'appendChild of a DocumentFragment inserts its children');

test(function() {
  var parent = el();
  var docFragment = document.createDocumentFragment();
  assert_equals(docFragment.nodeType, Node.DOCUMENT_FRAGMENT_NODE);
  var e = document.createComment('c');
  parent.appendChild(e);
  assert_equals(parent.firstChild.nodeType, Node.COMMENT_NODE);
  assert_equals(parent.firstChild.data, 'c');
}, 'appendChild accepts CharacterData children');
