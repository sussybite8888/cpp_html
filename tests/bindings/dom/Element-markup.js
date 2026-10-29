// Hand-ported from web-platform-tests/wpt domparsing/innerhtml-01.xhtml, innerhtml-03.xhtml, outerhtml-01.html, insert-adjacent.html, createContextualFragment.html (XML-document behaviour; the HTML parser variants need the HTML element classes) at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function xmlDoc() {
  var doc = document.implementation.createDocument(NS, 'root');
  return doc;
}

test(function() {
  var doc = xmlDoc(), r = doc.documentElement;
  r.innerHTML = '<a xmlns="urn:x-test" id="1">text</a><b xmlns="urn:x-test"/>';
  assert_equals(r.childNodes.length, 2);
  assert_equals(r.firstChild.localName, 'a');
  assert_equals(r.firstChild.getAttribute('id'), '1');
  assert_equals(r.innerHTML, '<a xmlns="urn:x-test" id="1">text</a><b xmlns="urn:x-test"/>');
  r.innerHTML = '';
  assert_equals(r.childNodes.length, 0);
  assert_equals(r.innerHTML, '');
  r.innerHTML = null;
  assert_equals(r.childNodes.length, 0, '[LegacyNullToEmptyString]');
}, 'innerHTML parses and serializes XML in an XML document');

test(function() {
  var doc = xmlDoc(), r = doc.documentElement;
  assert_throws_dom('SyntaxError', function() { r.innerHTML = '<unclosed'; });
  assert_throws_dom('SyntaxError', function() { r.innerHTML = '<a xmlns="urn:x-test"></b>'; });
  assert_throws_dom('SyntaxError', function() { r.innerHTML = '<p:undeclared/>'; });
  assert_equals(r.childNodes.length, 0, 'a failed parse leaves the children alone');
}, 'innerHTML throws SyntaxError on malformed XML');

test(function() {
  var doc = xmlDoc(), r = doc.documentElement;
  r.innerHTML = '<a xmlns="urn:x-test"><k xmlns="urn:x-test"/></a>';
  var a = r.firstChild;
  assert_equals(a.outerHTML, '<a xmlns="urn:x-test"><k/></a>');
  a.outerHTML = '<n xmlns="urn:x-test"/><m xmlns="urn:x-test"/>';
  assert_equals(r.childNodes.length, 2);
  assert_equals(r.firstChild.localName, 'n');
  assert_equals(a.parentNode, null, 'the old element is replaced');
  assert_throws_dom('NoModificationAllowedError', function() { doc.documentElement.parentNode === doc && (r.outerHTML = '<x xmlns="urn:x-test"/>'); });
}, 'outerHTML getter and setter');

test(function() {
  var doc = xmlDoc(), r = doc.documentElement;
  r.innerHTML = '<a xmlns="urn:x-test"/>';
  var a = r.firstChild;
  a.insertAdjacentHTML('beforebegin', '<p xmlns="urn:x-test"/>');
  a.insertAdjacentHTML('afterend', '<q xmlns="urn:x-test"/>');
  a.insertAdjacentHTML('afterbegin', '<f xmlns="urn:x-test"/>');
  a.insertAdjacentHTML('beforeend', '<l xmlns="urn:x-test"/>');
  assert_array_equals(Array.from(r.childNodes).map(function(n) { return n.localName; }), ['p', 'a', 'q']);
  assert_array_equals(Array.from(a.childNodes).map(function(n) { return n.localName; }), ['f', 'l']);
  a.insertAdjacentHTML('BeforeEnd', '<m xmlns="urn:x-test"/>');
  assert_equals(a.lastChild.localName, 'm', 'positions are ASCII case-insensitive');
  assert_throws_dom('SyntaxError', function() { a.insertAdjacentHTML('inside', '<x/>'); });
  assert_throws_dom('NoModificationAllowedError', function() { r.insertAdjacentHTML('beforebegin', '<x xmlns="urn:x-test"/>'); }, 'the document element has no element parent');
}, 'insertAdjacentHTML');

test(function() {
  var doc = xmlDoc(), r = doc.documentElement;
  var range = doc.createRange();
  range.selectNodeContents(r);
  var f = range.createContextualFragment('<a xmlns="urn:x-test">hi</a>tail');
  assert_true(f instanceof DocumentFragment);
  assert_equals(f.childNodes.length, 2);
  assert_equals(f.firstChild.textContent, 'hi');
  assert_equals(f.ownerDocument, doc);
  assert_equals(r.childNodes.length, 0, 'the fragment is not inserted');
  assert_throws_dom('SyntaxError', function() { range.createContextualFragment('<a'); });
  assert_throws_js(TypeError, function() { range.createContextualFragment(); });
}, 'Range.createContextualFragment');
