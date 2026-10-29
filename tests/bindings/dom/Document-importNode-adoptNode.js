// Hand-ported from web-platform-tests/wpt dom/nodes/Document-importNode.html, Document-adoptNode.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }
// Shadow hosts must be HTML elements (DOM section 4.9). The HTML element classes are bound by html-elements-core; until
// then createElementNS(XHTML, ...) returns null and the helper falls back to a plain element, which dom accepts.
function shadowHost() { return document.createElementNS('http://www.w3.org/1999/xhtml', 'div') || el(); }

test(function() {
  var other = document.implementation.createDocument('urn:x', 'r');
  var e = el(); e.setAttribute('a', '1'); e.append('text', el('child'));
  var imp = other.importNode(e);
  assert_equals(imp.ownerDocument, other);
  assert_equals(imp.childNodes.length, 0, 'importNode defaults to shallow');
  assert_equals(imp.getAttribute('a'), '1');
  assert_equals(e.ownerDocument, document, 'the source is untouched');
  var deep = other.importNode(e, true);
  assert_equals(deep.childNodes.length, 2);
  assert_equals(deep.lastChild.ownerDocument, other);
  assert_equals(deep.attributes[0].ownerDocument, other);
  var viaOptions = other.importNode(e, {selfOnly: true});
  assert_equals(viaOptions.childNodes.length, 0);
  assert_equals(other.importNode(e, {selfOnly: false}).childNodes.length, 2);
}, 'importNode clones into the document');

test(function() {
  assert_throws_dom('NotSupportedError', function() { document.importNode(document); });
  assert_throws_dom('NotSupportedError', function() { document.importNode(document.implementation.createDocument(null, null)); });
  var sr = shadowHost().attachShadow({mode: 'open'});
  assert_throws_dom('NotSupportedError', function() { document.importNode(sr); });
  assert_throws_js(TypeError, function() { document.importNode(null); });
  assert_throws_js(TypeError, function() { document.importNode(); });
  var f = document.createDocumentFragment(); f.append(el());
  assert_equals(document.importNode(f, true).childNodes.length, 1);
}, 'importNode errors');

test(function() {
  var other = document.implementation.createDocument('urn:x', 'r');
  var parent = el(), child = el('c'), text = document.createTextNode('t');
  child.append(text);
  parent.append(child);
  var adopted = other.adoptNode(child);
  assert_equals(adopted, child);
  assert_equals(child.ownerDocument, other);
  assert_equals(text.ownerDocument, other, 'descendants are adopted too');
  assert_equals(child.parentNode, null);
  assert_equals(parent.childNodes.length, 0);
  assert_equals(other.adoptNode(child), child, 'adopting into the same document is allowed');
}, 'adoptNode moves the subtree between documents');

test(function() {
  var other = document.implementation.createDocument('urn:x', 'r');
  var e = el(); e.setAttribute('a', '1');
  var attr = e.attributes[0];
  other.adoptNode(e);
  assert_equals(attr.ownerDocument, other);
  assert_equals(attr.ownerElement, e);
  var a = document.createAttribute('loose');
  other.adoptNode(a);
  assert_equals(a.ownerDocument, other);
  assert_throws_dom('NotSupportedError', function() { other.adoptNode(document); });
  assert_throws_dom('NotSupportedError', function() { other.adoptNode(other); });
  assert_throws_dom('HierarchyRequestError', function() { other.adoptNode(shadowHost().attachShadow({mode: 'open'})); });
  assert_throws_js(TypeError, function() { other.adoptNode(null); });
}, 'adoptNode of attributes and errors');

test(function() {
  var other = document.implementation.createDocument('urn:x', 'r');
  var r = document.createRange(); var t = document.createTextNode('abc'); var p = el(), q = el('q'); p.append(t); q.append(p);
  r.setStart(t, 1);
  other.adoptNode(p);
  assert_equals(r.startContainer, q, 'live ranges move to the old position of the removed node (DOM section 4.2.3 remove)');
  assert_equals(r.startOffset, 0);
  var it = other.createNodeIterator(p);
  assert_equals(it.root, p);
}, 'adoptNode removes the node first, updating ranges');
