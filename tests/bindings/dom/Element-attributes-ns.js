// Hand-ported from web-platform-tests/wpt dom/nodes/Element-hasAttributeNS.html,Element-getAttributeNS.html,Element-setAttributeNS.html,Element-removeAttributeNS.html,attributes.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var e = el();
  e.setAttributeNS('urn:a', 'p:x', '1');
  assert_equals(e.getAttributeNS('urn:a', 'x'), '1');
  assert_equals(e.getAttributeNS('urn:b', 'x'), null);
  assert_equals(e.getAttributeNS(null, 'x'), null);
  assert_true(e.hasAttributeNS('urn:a', 'x'));
  assert_false(e.hasAttributeNS('urn:a', 'p:x'));
  e.setAttributeNS(null, 'plain', 'v');
  assert_equals(e.getAttributeNS(null, 'plain'), 'v');
  assert_equals(e.getAttributeNS('', 'plain'), 'v', 'the empty namespace is null');
  assert_true(e.hasAttributeNS('', 'plain'));
  e.removeAttributeNS('urn:a', 'x');
  assert_false(e.hasAttributeNS('urn:a', 'x'));
  assert_equals(e.attributes.length, 1);
}, 'Namespaced attribute accessors');

test(function() {
  var e = el();
  assert_throws_dom('NamespaceError', function() { e.setAttributeNS(null, 'p:x', '1'); });
  assert_throws_dom('NamespaceError', function() { e.setAttributeNS('urn:a', 'xml:x', '1'); });
  assert_throws_dom('NamespaceError', function() { e.setAttributeNS('urn:a', 'xmlns:x', '1'); });
  assert_throws_dom('NamespaceError', function() { e.setAttributeNS('urn:a', 'xmlns', '1'); });
  assert_throws_dom('NamespaceError', function() { e.setAttributeNS('http://www.w3.org/2000/xmlns/', 'a', '1'); });
  assert_throws_dom('InvalidCharacterError', function() { e.setAttributeNS('urn:a', 'p:', '1'); });
  assert_throws_dom('InvalidCharacterError', function() { e.setAttributeNS('urn:a', 'a b', '1'); });
  e.setAttributeNS('http://www.w3.org/2000/xmlns/', 'xmlns:x', 'urn:v');
  e.setAttributeNS('http://www.w3.org/XML/1998/namespace', 'xml:lang', 'en');
  assert_equals(e.getAttributeNS('http://www.w3.org/XML/1998/namespace', 'lang'), 'en');
}, 'setAttributeNS validation (DOM section 3.5 validate and extract)');

test(function() {
  var e = el();
  e.setAttributeNS('urn:a', 'p:x', '1');
  e.setAttributeNS('urn:a', 'q:x', '2');
  assert_equals(e.attributes.length, 1, 'same namespace and local name replaces the value');
  assert_equals(e.getAttributeNS('urn:a', 'x'), '2');
  assert_equals(e.attributes[0].name, 'p:x', 'the original qualified name stays');
}, 'setAttributeNS replaces by (namespace, localName)');

test(function() {
  var e = el();
  e.setAttribute('a', '1'); e.setAttribute('b', '2');
  var attrs = e.attributes;
  assert_true(attrs instanceof NamedNodeMap);
  assert_equals(attrs.length, 2);
  assert_equals(attrs[0].name, 'a');
  assert_equals(attrs.item(1).name, 'b');
  assert_equals(attrs.item(2), null);
  assert_equals(attrs[2], undefined);
  assert_equals(attrs.a.value, '1', 'named property access');
  assert_equals(attrs.getNamedItem('b').value, '2');
  assert_equals(attrs.getNamedItem('c'), null);
  assert_equals(attrs, e.attributes, 'SameObject');
  assert_array_equals(Object.getOwnPropertyNames(attrs), ['0', '1', 'a', 'b']);
  var values = [];
  for (var i = 0; i < attrs.length; i++) values.push(attrs[i].value);
  assert_array_equals(values, ['1', '2']);
  assert_array_equals(Array.from(attrs).map(function(a) { return a.name; }), ['a', 'b'], 'iterable');
}, 'NamedNodeMap indexed and named access');

test(function() {
  var e = el(), f = el();
  var a = document.createAttribute('n'); a.value = 'v';
  assert_equals(e.setAttributeNode(a), null);
  assert_equals(a.ownerElement, e);
  assert_equals(e.getAttribute('n'), 'v');
  assert_equals(e.getAttributeNode('n'), a);
  assert_throws_dom('InUseAttributeError', function() { f.setAttributeNode(a); });
  var b = document.createAttribute('n'); b.value = 'w';
  assert_equals(e.setAttributeNode(b), a, 'returns the replaced attribute');
  assert_equals(a.ownerElement, null);
  assert_equals(e.removeAttributeNode(b), b);
  assert_throws_dom('NotFoundError', function() { e.removeAttributeNode(b); });
  assert_equals(e.attributes.length, 0);
  var ns = document.createAttributeNS('urn:q', 'q:z'); ns.value = '1';
  e.setAttributeNodeNS(ns);
  assert_equals(e.getAttributeNodeNS('urn:q', 'z'), ns);
  assert_equals(e.attributes.removeNamedItemNS('urn:q', 'z'), ns);
  assert_throws_dom('NotFoundError', function() { e.attributes.removeNamedItem('zz'); });
}, 'Attr nodes: set, replace, remove, ownership');

test(function() {
  var e = el();
  var a = document.createAttribute('n');
  e.setAttributeNode(a);
  a.value = 'changed';
  assert_equals(e.getAttribute('n'), 'changed', 'an Attr is live');
  e.setAttribute('n', 'again');
  assert_equals(a.value, 'again');
  e.removeAttribute('n');
  assert_equals(a.ownerElement, null);
  assert_equals(a.value, 'again');
}, 'Attr objects are live views of the element attribute');
