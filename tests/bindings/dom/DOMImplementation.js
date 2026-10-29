// Hand-ported from web-platform-tests/wpt dom/nodes/DOMImplementation-createDocument.html, DOMImplementation-createHTMLDocument.html, DOMImplementation-createDocumentType.html, DOMImplementation-hasFeature.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var impl = document.implementation;
  assert_true(impl instanceof DOMImplementation);
  assert_equals(impl, document.implementation, 'SameObject');
  assert_true(impl.hasFeature());
  assert_true(impl.hasFeature('anything', '1.0'));
  var other = document.implementation.createDocument(null, null);
  assert_not_equals(other.implementation, impl);
}, 'document.implementation');

test(function() {
  var dt = document.implementation.createDocumentType('qname', 'pub', 'sys');
  assert_true(dt instanceof DocumentType);
  assert_equals(dt.name, 'qname'); assert_equals(dt.publicId, 'pub'); assert_equals(dt.systemId, 'sys');
  assert_equals(dt.ownerDocument, document);
  assert_equals(dt.nodeName, 'qname');
  assert_throws_dom('InvalidCharacterError', function() { document.implementation.createDocumentType('a b', '', ''); });
  assert_throws_js(TypeError, function() { document.implementation.createDocumentType('a', ''); });
  document.implementation.createDocumentType('a:b:c', '', '');
}, 'createDocumentType');

test(function() {
  var impl = document.implementation;
  var doc = impl.createDocument(null, null);
  assert_equals(doc.documentElement, null);
  assert_equals(doc.doctype, null);
  assert_equals(doc.childNodes.length, 0);
  assert_equals(doc.contentType, 'application/xml');
  assert_equals(doc.URL, document.URL);
  assert_equals(doc.characterSet, 'UTF-8');
  assert_equals(doc.compatMode, 'CSS1Compat');
  assert_equals(doc.nodeName, '#document');
  var dt = impl.createDocumentType('root', '', '');
  var d2 = impl.createDocument('urn:ns', 'p:root', dt);
  assert_equals(d2.doctype, dt);
  assert_equals(dt.ownerDocument, d2, 'the doctype is adopted');
  assert_equals(d2.documentElement.namespaceURI, 'urn:ns');
  assert_equals(d2.documentElement.prefix, 'p');
  assert_equals(d2.childNodes.length, 2);
  assert_equals(impl.createDocument('http://www.w3.org/1999/xhtml', 'html').contentType, 'application/xhtml+xml');
  assert_equals(impl.createDocument('http://www.w3.org/2000/svg', 'svg').contentType, 'image/svg+xml');
  assert_equals(impl.createDocument('urn:x', '').documentElement, null, 'an empty qualified name makes no element');
}, 'createDocument');

test(function() {
  var impl = document.implementation;
  assert_throws_dom('NamespaceError', function() { impl.createDocument(null, 'p:q'); });
  assert_throws_dom('InvalidCharacterError', function() { impl.createDocument('urn:x', 'a b'); });
  assert_throws_dom('NamespaceError', function() { impl.createDocument('urn:x', 'xmlns:a'); });
  assert_throws_js(TypeError, function() { impl.createDocument(); });
  assert_throws_js(TypeError, function() { impl.createDocument(null, null, {}); });
  var d = impl.createDocument(null, null, undefined);
  assert_equals(d.doctype, null);
}, 'createDocument errors');

// The HTML element classes (head, body, title) are bound by html-elements-core: until then their wrappers are null.
test_skip_until('html-elements-core', function() {
  var impl = document.implementation;
  var doc = impl.createHTMLDocument('title text');
  assert_true(doc instanceof Document);
  assert_equals(doc.contentType, 'text/html');
  assert_equals(doc.compatMode, 'CSS1Compat');
  assert_equals(doc.doctype.name, 'html');
  assert_equals(doc.doctype.publicId, '');
  assert_equals(doc.URL, 'about:blank');
  assert_equals(doc.title, 'title text');
  assert_equals(doc.childNodes.length, 2);
  assert_equals(doc.documentElement.localName, 'html');
  assert_equals(doc.documentElement.firstChild.localName, 'head');
  assert_equals(doc.documentElement.lastChild.localName, 'body');
  var noTitle = impl.createHTMLDocument();
  assert_equals(noTitle.documentElement.firstChild.childNodes.length, 0, 'omitted title makes no <title>');
  var empty = impl.createHTMLDocument('');
  assert_equals(empty.documentElement.firstChild.childNodes.length, 1, 'an empty title still creates <title>');
  assert_equals(impl.createHTMLDocument(undefined).documentElement.firstChild.childNodes.length, 0);
  assert_equals(impl.createHTMLDocument(null).title, 'null');
}, 'createHTMLDocument');
