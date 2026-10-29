// Hand-ported from web-platform-tests/wpt dom/nodes/Document-createElement.html, Document-createElementNS.html, Document-createTextNode.html, Document-createComment.html, Document-createProcessingInstruction.html, Document-createAttribute.html, Document-createEvent.https.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

var XHTML = 'http://www.w3.org/1999/xhtml', SVG = 'http://www.w3.org/2000/svg', XMLNS = 'http://www.w3.org/2000/xmlns/', XML = 'http://www.w3.org/XML/1998/namespace';

test(function() {
  var doc = document.implementation.createDocument(null, null);
  var e = doc.createElement('Foo');
  assert_equals(e.localName, 'Foo', 'XML documents keep case');
  assert_equals(e.namespaceURI, null);
  assert_equals(e.tagName, 'Foo');
  assert_throws_dom('InvalidCharacterError', function() { doc.createElement(''); });
  assert_throws_dom('InvalidCharacterError', function() { doc.createElement('a b'); });
  assert_throws_dom('InvalidCharacterError', function() { doc.createElement('a>'); });
  assert_throws_js(TypeError, function() { doc.createElement(); });
}, 'createElement in an XML document');

test(function() {
  var cases = [
    [null, 'a', null, null, 'a'], ['urn:x', 'p:a', 'p', 'a', 'p:a'], ['urn:svg', 'svg', null, 'svg', 'svg'],
    ['urn:x', 'x:y', 'x', 'y', 'x:y'], ['', 'a', null, 'a', 'a'], [XML, 'xml:lang', 'xml', 'lang', 'xml:lang'],
    [XMLNS, 'xmlns:a', 'xmlns', 'a', 'xmlns:a'], [XMLNS, 'xmlns', null, 'xmlns', 'xmlns']
  ];
  cases.forEach(function(c) {
    var e = document.createElementNS(c[0], c[1]);
    assert_equals(e.namespaceURI, c[0] === '' ? null : c[0], c[1] + ' namespace');
    assert_equals(e.prefix, c[2], c[1] + ' prefix');
    assert_equals(e.localName, c[3] || c[1], c[1] + ' localName');
    assert_equals(e.tagName, c[4]);
  });
}, 'createElementNS valid names');

test(function() {
  assert_throws_dom('NamespaceError', function() { document.createElementNS(null, 'p:a'); });
  assert_throws_dom('NamespaceError', function() { document.createElementNS('urn:x', 'xml:a'); });
  assert_throws_dom('NamespaceError', function() { document.createElementNS('urn:x', 'xmlns:a'); });
  assert_throws_dom('NamespaceError', function() { document.createElementNS(XMLNS, 'a'); });
  assert_throws_dom('NamespaceError', function() { document.createElementNS('urn:x', 'xmlns'); });
  assert_throws_dom('InvalidCharacterError', function() { document.createElementNS('urn:x', ''); });
  assert_throws_dom('InvalidCharacterError', function() { document.createElementNS('urn:x', 'a:'); });
  assert_throws_dom('InvalidCharacterError', function() { document.createElementNS('urn:x', ':a'); });
  assert_throws_dom('InvalidCharacterError', function() { document.createElementNS('urn:x', 'a b'); });
  assert_throws_js(TypeError, function() { document.createElementNS('urn:x'); });
}, 'createElementNS errors (DOM section 3.5 validate and extract)');

test(function() {
  var t = document.createTextNode('x');
  assert_true(t instanceof Text); assert_equals(t.ownerDocument, document);
  assert_equals(document.createTextNode(undefined).data, 'undefined');
  assert_equals(document.createTextNode(null).data, 'null');
  assert_equals(document.createTextNode(1.5).data, '1.5');
  assert_throws_js(TypeError, function() { document.createTextNode(); });
  assert_equals(document.createComment('c').data, 'c');
  assert_throws_js(TypeError, function() { document.createComment(); });
  assert_equals(document.createComment('--> ok in DOM').data, '--> ok in DOM');
  var doc = document.implementation.createDocument(null, null);
  assert_equals(doc.createCDATASection('x]]y').nodeType, Node.CDATA_SECTION_NODE);
  assert_throws_dom('InvalidCharacterError', function() { doc.createCDATASection('a]]>b'); });
  assert_throws_dom('NotSupportedError', function() { document.createCDATASection('x'); });
}, 'createTextNode, createComment and createCDATASection');

test(function() {
  var pi = document.createProcessingInstruction('target', 'some data');
  assert_equals(pi.target, 'target'); assert_equals(pi.data, 'some data'); assert_equals(pi.nodeType, 7);
  assert_throws_dom('InvalidCharacterError', function() { document.createProcessingInstruction('a b', 'x'); });
  assert_throws_dom('InvalidCharacterError', function() { document.createProcessingInstruction('', 'x'); });
  assert_throws_dom('InvalidCharacterError', function() { document.createProcessingInstruction('t', 'a?>b'); });
  assert_equals(document.createProcessingInstruction('t', '').data, '');
  assert_throws_js(TypeError, function() { document.createProcessingInstruction('t'); });
}, 'createProcessingInstruction');

test(function() {
  var doc = document.implementation.createDocument(null, null);
  var a = doc.createAttribute('Foo');
  assert_equals(a.name, 'Foo');
  assert_equals(a.ownerElement, null);
  assert_equals(a.ownerDocument, doc);
  assert_throws_dom('InvalidCharacterError', function() { doc.createAttribute(''); });
  assert_throws_dom('InvalidCharacterError', function() { doc.createAttribute('a b'); });
  var ns = doc.createAttributeNS('urn:q', 'q:x');
  assert_equals(ns.namespaceURI, 'urn:q'); assert_equals(ns.prefix, 'q'); assert_equals(ns.localName, 'x'); assert_equals(ns.name, 'q:x');
}, 'createAttribute and createAttributeNS');

test(function() {
  ['Event', 'Events', 'HTMLEvents', 'UIEvent', 'UIEvents', 'MouseEvent', 'MouseEvents', 'KeyboardEvent', 'CustomEvent',
   'CompositionEvent', 'FocusEvent', 'TextEvent', 'MessageEvent', 'StorageEvent', 'DragEvent', 'HashChangeEvent',
   'BeforeUnloadEvent'].forEach(function(name) {
    var e = document.createEvent(name);
    assert_true(e instanceof Event, name);
    assert_equals(e.type, '', name + ' type');
    assert_false(e.isTrusted);
    assert_equals(e.eventPhase, 0);
  });
  var e = document.createEvent('event');
  assert_equals(Object.getPrototypeOf(e), Event.prototype, 'interface names are ASCII case-insensitive');
  assert_equals(Object.getPrototypeOf(document.createEvent('CustomEvent')), CustomEvent.prototype);
  assert_equals(Object.getPrototypeOf(document.createEvent('MouseEvents')), MouseEvent.prototype);
  assert_throws_dom('NotSupportedError', function() { document.createEvent('NoSuchEvent'); });
  assert_throws_dom('NotSupportedError', function() { document.createEvent(''); });
  assert_throws_js(TypeError, function() { document.createEvent(); });
  e.initEvent('foo', true, true);
  assert_equals(e.type, 'foo'); assert_true(e.bubbles); assert_true(e.cancelable);
}, 'createEvent');

test(function() {
  var f = document.createDocumentFragment();
  assert_equals(f.nodeType, 11); assert_equals(f.ownerDocument, document);
  var r = document.createRange();
  assert_true(r.collapsed);
  assert_equals(r.startContainer, document);
  assert_equals(r.commonAncestorContainer, document);
}, 'createDocumentFragment and createRange');
