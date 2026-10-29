// Hand-ported from web-platform-tests/wpt dom/nodes/Node-textContent.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  // textContent of a Document and a DocumentType is null and setting it does nothing
  var doc = document.implementation.createDocument('urn:x', 'root');
  assert_equals(doc.textContent, null);
  doc.textContent = 'ignored';
  assert_equals(doc.documentElement.localName, 'root');
  var dt = document.implementation.createDocumentType('a', '', '');
  assert_equals(dt.textContent, null);
  dt.textContent = 'x';
  assert_equals(dt.name, 'a');
}, 'textContent of Document and DocumentType is null');

test(function() {
  var t = document.createTextNode('abc'), c = document.createComment('cmt');
  var pi = document.createProcessingInstruction('t', 'pi-data');
  assert_equals(t.textContent, 'abc'); assert_equals(c.textContent, 'cmt'); assert_equals(pi.textContent, 'pi-data');
  t.textContent = 'x'; c.textContent = 'y'; pi.textContent = 'z';
  assert_equals(t.data, 'x'); assert_equals(c.data, 'y'); assert_equals(pi.data, 'z');
  t.textContent = null; assert_equals(t.data, '');
}, 'textContent of CharacterData');

test(function() {
  var e = el(); e.appendChild(document.createTextNode('a'));
  var inner = el('i'); inner.appendChild(document.createTextNode('b')); e.appendChild(inner);
  e.appendChild(document.createComment('NOT')); e.appendChild(document.createTextNode('c'));
  e.appendChild(document.createProcessingInstruction('t', 'NOT'));
  assert_equals(e.textContent, 'abc', 'descendant Text nodes only, in tree order');
  var f = document.createDocumentFragment(); f.appendChild(document.createTextNode('q'));
  assert_equals(f.textContent, 'q');
}, 'textContent getter concatenates descendant text');

test(function() {
  var e = el(); var old = el('old'); e.appendChild(old);
  e.textContent = 'new';
  assert_equals(e.childNodes.length, 1);
  assert_equals(e.firstChild.nodeType, Node.TEXT_NODE);
  assert_equals(e.firstChild.data, 'new');
  assert_equals(old.parentNode, null);
  e.textContent = '';
  assert_equals(e.childNodes.length, 0, 'the empty string replaces all with nothing');
  e.textContent = null;
  assert_equals(e.childNodes.length, 0);
  e.textContent = 42;
  assert_equals(e.textContent, '42');
}, 'textContent setter replaces all children');

test(function() {
  var e = el(); var a = el();
  a.setAttribute('v', '1');
  var at = a.attributes[0];
  assert_equals(at.textContent, '1');
  at.textContent = '2';
  assert_equals(a.getAttribute('v'), '2');
}, 'textContent of an Attr is its value');
