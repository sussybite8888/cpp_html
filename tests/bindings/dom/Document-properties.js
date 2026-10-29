// Hand-ported from web-platform-tests/wpt dom/nodes/Document-URL.html, Document-characterSet-normalization.html, Document-contentType, Document-doctype.html, Document-documentElement.html, Document-getElementsByTagName.html, DocumentFragment-getElementById.html, Document-adoptNode at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'root');
  assert_equals(doc.URL, document.URL);
  assert_equals(doc.documentURI, doc.URL);
  assert_equals(doc.compatMode, 'CSS1Compat');
  assert_equals(doc.characterSet, 'UTF-8'); assert_equals(doc.charset, 'UTF-8'); assert_equals(doc.inputEncoding, 'UTF-8');
  assert_equals(doc.contentType, 'application/xml');
  assert_equals(doc.nodeType, Node.DOCUMENT_NODE);
  assert_equals(doc.documentElement.localName, 'root');
  assert_equals(doc.doctype, null);
  assert_equals(doc.firstChild, doc.documentElement);
  assert_equals(doc.ownerDocument, null);
  assert_equals(doc.parentNode, null);
  assert_equals(doc.children.length, 1);
  assert_equals(doc.childElementCount, 1);
  assert_equals(doc.firstElementChild, doc.documentElement);
  assert_equals(doc.getRootNode(), doc);
  assert_true(doc instanceof Node);
}, 'Document attributes of a created XML document');

test(function() {
  var doc = document.implementation.createDocument(null, null);
  var dt = doc.implementation.createDocumentType('n', 'p', 's');
  doc.appendChild(dt);
  assert_equals(doc.doctype, dt);
  var e = doc.createElement('r'); doc.appendChild(e);
  assert_equals(doc.documentElement, e);
  doc.removeChild(dt);
  assert_equals(doc.doctype, null);
  assert_equals(dt.ownerDocument, doc);
  assert_equals(doc.firstChild, e);
}, 'doctype and documentElement are live');

test(function() {
  var doc = document.implementation.createDocument(null, null);
  var r = doc.createElement('r'); doc.appendChild(r);
  var a = doc.createElement('a'); a.setAttribute('id', 'dup'); var b = doc.createElement('b'); b.setAttribute('id', 'dup');
  r.append(a, b);
  assert_equals(doc.getElementById('dup'), a, 'the first in tree order');
  r.removeChild(a);
  assert_equals(doc.getElementById('dup'), b);
  var frag = doc.createDocumentFragment(); var inner = doc.createElement('i'); inner.id = 'fid'; frag.append(inner);
  assert_equals(frag.getElementById('fid'), inner);
  assert_equals(frag.getElementById('nope'), null);
  assert_equals(frag.getElementById(''), null);
  b.setAttribute('id', 'changed');
  assert_equals(doc.getElementById('dup'), null);
  assert_equals(doc.getElementById('changed'), b);
  b.removeAttribute('id');
  assert_equals(doc.getElementById('changed'), null);
}, 'getElementById tracks id changes');

test(function() {
  var doc = document.implementation.createDocument(null, null);
  assert_throws_dom('HierarchyRequestError', function() { doc.appendChild(doc.createTextNode('x')); });
  assert_throws_dom('HierarchyRequestError', function() { doc.appendChild(doc.createDocumentFragment()).x; doc.appendChild(doc); });
  var f = doc.createDocumentFragment(); f.append(doc.createElement('a'), doc.createElement('b'));
  assert_throws_dom('HierarchyRequestError', function() { doc.appendChild(f); }, 'a fragment with two elements');
  var ok = doc.createDocumentFragment(); ok.append(doc.createComment('c'), doc.createElement('a'));
  doc.appendChild(ok);
  assert_equals(doc.childNodes.length, 2);
}, 'Document child restrictions');
