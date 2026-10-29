// Hand-ported from web-platform-tests/wpt dom/nodes/Node-lookupNamespaceURI.html, Node-lookupPrefix (Node-isDefaultNamespace.html), Element-matches.html, Element-closest.html, Element-webkitMatchesSelector, ParentNode-querySelector-All.html (selected) at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var doc = document.implementation.createDocument(null, null);
  var root = doc.createElementNS('urn:a', 'p:root');
  root.setAttributeNS('http://www.w3.org/2000/xmlns/', 'xmlns:p', 'urn:a');
  root.setAttributeNS('http://www.w3.org/2000/xmlns/', 'xmlns', 'urn:default');
  doc.appendChild(root);
  var kid = doc.createElementNS('urn:default', 'kid'); root.appendChild(kid);
  var text = doc.createTextNode('t'); kid.appendChild(text);
  assert_equals(root.lookupNamespaceURI('p'), 'urn:a');
  assert_equals(kid.lookupNamespaceURI('p'), 'urn:a');
  assert_equals(kid.lookupNamespaceURI(null), 'urn:default');
  assert_equals(kid.lookupNamespaceURI(''), 'urn:default', 'the empty string is the default namespace');
  assert_equals(text.lookupNamespaceURI(null), 'urn:default');
  assert_equals(kid.lookupNamespaceURI('nope'), null);
  assert_equals(kid.lookupNamespaceURI('xml'), 'http://www.w3.org/XML/1998/namespace');
  assert_equals(kid.lookupNamespaceURI('xmlns'), 'http://www.w3.org/2000/xmlns/');
  assert_equals(doc.lookupNamespaceURI('p'), 'urn:a', 'a document looks at its document element');
  assert_equals(kid.lookupPrefix('urn:a'), 'p');
  assert_equals(kid.lookupPrefix('urn:default'), null);
  assert_equals(kid.lookupPrefix(null), null);
  assert_equals(kid.lookupPrefix(''), null);
  assert_true(kid.isDefaultNamespace('urn:default'));
  assert_false(kid.isDefaultNamespace('urn:a'));
  assert_true(kid.isDefaultNamespace(null) === false);
  assert_equals(doc.createDocumentFragment().lookupNamespaceURI('p'), null);
  assert_equals(document.implementation.createDocumentType('x', '', '').lookupNamespaceURI('p'), null);
  assert_throws_js(TypeError, function() { kid.lookupNamespaceURI(); });
}, 'lookupNamespaceURI, lookupPrefix and isDefaultNamespace');

// The selector engine is installed by style (style-selectors-invalidation); dom has a fallback for trivial selectors only.
test_skip_until('style-selectors-invalidation', function() {
  var doc = document.implementation.createDocument(null, null);
  var root = doc.createElementNS('urn:x', 'root');
  doc.appendChild(root);
  var a = doc.createElementNS('urn:x', 'a'); a.setAttribute('id', 'target'); a.className = 'k1 k2';
  var b = doc.createElementNS('urn:x', 'b');
  root.append(a, b); b.append(doc.createElementNS('urn:x', 'c'));
  assert_true(a.matches('a'));
  assert_true(a.matches('#target'));
  assert_true(a.matches('.k1.k2'));
  assert_true(a.matches('root > a'));
  assert_true(a.matches('a + b') === false);
  assert_true(b.matches('a + b'));
  assert_true(a.matches('a, b'));
  assert_false(a.matches('b'));
  assert_true(a.matches('[id=target]'));
  assert_true(a.matches(':first-child'));
  assert_true(b.matches(':last-child'));
  assert_true(a.matches(':not(b)'));
  assert_throws_dom('SyntaxError', function() { a.matches('!!'); });
  assert_throws_dom('SyntaxError', function() { a.matches(''); });
  assert_throws_js(TypeError, function() { a.matches(); });
  var c = b.firstChild;
  assert_equals(c.closest('b'), b);
  assert_equals(c.closest('c'), c);
  assert_equals(c.closest('root'), root);
  assert_equals(c.closest('a'), null);
  assert_equals(c.closest(':scope'), c);
  assert_throws_dom('SyntaxError', function() { c.closest('!!'); });
}, 'matches and closest');

test_skip_until('style-selectors-invalidation', function() {
  var doc = document.implementation.createDocument(null, null);
  var root = doc.createElementNS('urn:x', 'root'); doc.appendChild(root);
  var items = [];
  for (var i = 0; i < 4; i++) {
    var e = doc.createElementNS('urn:x', 'item'); e.setAttribute('n', i); e.className = i % 2 ? 'odd' : 'even'; root.appendChild(e); items.push(e);
  }
  assert_equals(root.querySelector('item'), items[0]);
  assert_equals(root.querySelector('.odd'), items[1]);
  assert_array_equals(Array.from(root.querySelectorAll('.even')), [items[0], items[2]]);
  assert_array_equals(Array.from(root.querySelectorAll('item:nth-child(odd)')), [items[0], items[2]]);
  assert_array_equals(Array.from(root.querySelectorAll('[n="3"], [n="0"]')), [items[0], items[3]], 'results are in tree order');
  assert_array_equals(Array.from(doc.querySelectorAll('root > item:last-child')), [items[3]]);
  assert_equals(root.querySelector(':scope > item'), items[0]);
  assert_equals(items[0].querySelector('item'), null);
  assert_equals(items[0].querySelectorAll('*').length, 0);
  assert_equals(doc.getElementsByTagName('item').length, 4);
  var f = doc.createDocumentFragment(); f.append(doc.createElementNS('urn:x', 'z'));
  assert_equals(f.querySelector('z').localName, 'z');
}, 'querySelector and querySelectorAll');
