// Hand-ported from web-platform-tests/wpt dom/nodes/Node-properties.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function props(node, expect) {
  for (var k in expect) assert_equals(node[k], expect[k], k);
}

test(function() {
  var e = document.createElementNS('urn:ns', 'p:Foo');
  props(e, {nodeType: 1, nodeName: 'p:Foo', nodeValue: null, localName: 'Foo', prefix: 'p', namespaceURI: 'urn:ns',
            tagName: 'p:Foo', ownerDocument: document, parentNode: null, parentElement: null, isConnected: false,
            firstChild: null, lastChild: null, previousSibling: null, nextSibling: null, textContent: ''});
  assert_false(e.hasChildNodes());
}, 'Element properties');

test(function() {
  var t = document.createTextNode('data');
  props(t, {nodeType: 3, nodeName: '#text', nodeValue: 'data', data: 'data', length: 4, textContent: 'data', ownerDocument: document});
  t.nodeValue = 'new'; assert_equals(t.data, 'new');
  t.nodeValue = null; assert_equals(t.data, '', 'null nodeValue is the empty string');
  var c = document.createComment('c');
  props(c, {nodeType: 8, nodeName: '#comment', nodeValue: 'c'});
  var pi = document.createProcessingInstruction('tgt', 'd');
  props(pi, {nodeType: 7, nodeName: 'tgt', nodeValue: 'd', target: 'tgt'});
  props(document.createDocumentFragment(), {nodeType: 11, nodeName: '#document-fragment', nodeValue: null, ownerDocument: document});
  var doc = document.implementation.createDocument('urn:x', 'r');
  props(doc, {nodeType: 9, nodeName: '#document', nodeValue: null, ownerDocument: null, parentNode: null});
  var dt = document.implementation.createDocumentType('n', 'p', 's');
  props(dt, {nodeType: 10, nodeName: 'n', nodeValue: null, name: 'n', publicId: 'p', systemId: 's'});
}, 'Leaf and container node properties');

test(function() {
  var a = document.createAttribute('Foo');
  props(a, {nodeType: 2, nodeName: 'foo', name: 'foo', localName: 'foo', value: '', nodeValue: '', textContent: '',
            ownerElement: null, namespaceURI: null, prefix: null, specified: true, parentNode: null});
  var e = el(); e.setAttributeNS('urn:q', 'q:att', 'v');
  var at = e.attributes[0];
  props(at, {nodeName: 'q:att', name: 'q:att', localName: 'att', prefix: 'q', namespaceURI: 'urn:q', value: 'v', ownerElement: e});
}, 'Attr properties');

test(function() {
  assert_equals(Node.ELEMENT_NODE, 1); assert_equals(Node.ATTRIBUTE_NODE, 2); assert_equals(Node.TEXT_NODE, 3);
  assert_equals(Node.CDATA_SECTION_NODE, 4); assert_equals(Node.ENTITY_REFERENCE_NODE, 5); assert_equals(Node.ENTITY_NODE, 6);
  assert_equals(Node.PROCESSING_INSTRUCTION_NODE, 7); assert_equals(Node.COMMENT_NODE, 8); assert_equals(Node.DOCUMENT_NODE, 9);
  assert_equals(Node.DOCUMENT_TYPE_NODE, 10); assert_equals(Node.DOCUMENT_FRAGMENT_NODE, 11); assert_equals(Node.NOTATION_NODE, 12);
  assert_equals(el().ELEMENT_NODE, 1, 'constants are on the prototype too');
  var d = Object.getOwnPropertyDescriptor(Node, 'ELEMENT_NODE');
  assert_false(d.writable); assert_true(d.enumerable); assert_false(d.configurable);
}, 'Node constants');

test(function() {
  var root = el('r'), a = el('a'), b = el('b'), c = el('c');
  root.appendChild(a); root.appendChild(b); root.appendChild(c);
  assert_equals(root.firstChild, a); assert_equals(root.lastChild, c);
  assert_equals(a.nextSibling, b); assert_equals(b.previousSibling, a); assert_equals(c.nextSibling, null);
  assert_equals(a.parentElement, root);
  assert_equals(root.getRootNode(), root); assert_equals(c.getRootNode(), root);
  assert_true(root.hasChildNodes());
  var t = document.createTextNode('x'); a.appendChild(t);
  assert_equals(t.parentElement, a);
  var f = document.createDocumentFragment(); f.appendChild(el());
  assert_equals(f.firstChild.parentNode, f);
  assert_equals(f.firstChild.parentElement, null, 'a fragment parent is not an element');
}, 'Tree links');

test(function() {
  var desc = Object.getOwnPropertyDescriptor(Node.prototype, 'nodeName');
  assert_equals(typeof desc.get, 'function'); assert_equals(desc.set, undefined);
  assert_equals(Object.getOwnPropertyDescriptor(Node.prototype, 'nodeValue').set.length, 1);
  assert_throws_js(TypeError, function() { desc.get.call({}); }, 'illegal invocation');
  assert_equals(Object.prototype.toString.call(el()), '[object Element]');
  assert_equals(Object.prototype.toString.call(document.createTextNode('')), '[object Text]');
  assert_equals(Object.getPrototypeOf(Text.prototype), CharacterData.prototype);
  assert_equals(Object.getPrototypeOf(CharacterData.prototype), Node.prototype);
  assert_equals(Object.getPrototypeOf(Node.prototype), EventTarget.prototype);
  assert_equals(Object.getPrototypeOf(Element), Node);
}, 'Node IDL surface');
