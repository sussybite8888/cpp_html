// Hand-ported from web-platform-tests/wpt dom/nodes/Node-cloneNode.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function check(node, deep) {
  var copy = node.cloneNode(deep);
  assert_not_equals(copy, node);
  assert_equals(copy.nodeType, node.nodeType);
  assert_equals(copy.nodeName, node.nodeName);
  assert_equals(copy.parentNode, null);
  assert_equals(copy.ownerDocument, node.ownerDocument);
  return copy;
}

test(function() {
  var e = document.createElementNS('urn:ns1', 'p:foo');
  e.setAttribute('a', '1');
  e.setAttributeNS('urn:ns2', 'q:b', '2');
  var c = check(e, false);
  assert_equals(c.namespaceURI, 'urn:ns1');
  assert_equals(c.prefix, 'p');
  assert_equals(c.localName, 'foo');
  assert_equals(c.attributes.length, 2);
  assert_equals(c.getAttribute('a'), '1');
  assert_equals(c.getAttributeNS('urn:ns2', 'b'), '2');
  assert_not_equals(c.attributes[0], e.attributes[0]);
}, 'cloneNode copies the element name, namespace, prefix and attributes');

test(function() {
  var e = el(); var child = el('child'); child.appendChild(document.createTextNode('hi'));
  e.appendChild(child);
  assert_equals(e.cloneNode(false).childNodes.length, 0);
  assert_equals(e.cloneNode().childNodes.length, 0, 'the argument defaults to false');
  var deep = e.cloneNode(true);
  assert_equals(deep.childNodes.length, 1);
  assert_not_equals(deep.firstChild, child);
  assert_equals(deep.firstChild.firstChild.data, 'hi');
  assert_true(deep.isEqualNode(e));
}, 'cloneNode depth');

test(function() {
  var t = document.createTextNode('data'); assert_equals(check(t, false).data, 'data');
  var c = document.createComment('cc'); assert_equals(check(c, true).data, 'cc');
  var pi = document.createProcessingInstruction('target', 'data');
  var pc = check(pi, false);
  assert_equals(pc.target, 'target'); assert_equals(pc.data, 'data');
  var f = document.createDocumentFragment(); f.appendChild(el());
  assert_equals(check(f, true).childNodes.length, 1);
  var dt = document.implementation.createDocumentType('html', 'pub', 'sys');
  var dc = check(dt, false);
  assert_equals(dc.name, 'html'); assert_equals(dc.publicId, 'pub'); assert_equals(dc.systemId, 'sys');
}, 'cloneNode of character data, fragments, doctypes and processing instructions');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'root', null);
  doc.documentElement.appendChild(doc.createElementNS('urn:x', 'k'));
  var copy = doc.cloneNode(true);
  assert_not_equals(copy, doc);
  assert_equals(copy.nodeType, Node.DOCUMENT_NODE);
  assert_equals(copy.documentElement.localName, 'root');
  assert_equals(copy.documentElement.firstChild.localName, 'k');
  assert_equals(copy.documentElement.ownerDocument, copy);
  assert_equals(copy.contentType, doc.contentType);
  assert_equals(copy.cloneNode(false).documentElement, null);
}, 'cloneNode of a Document');

test(function() {
  var a = document.createAttribute('x'); a.value = 'v';
  var c = a.cloneNode();
  assert_equals(c.name, 'x'); assert_equals(c.value, 'v');
  assert_not_equals(c, a);
  assert_equals(c.ownerElement, null);
}, 'cloneNode of an Attr');
