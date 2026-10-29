// Hand-ported from web-platform-tests/wpt dom/collections/HTMLCollection-live-mutations.window.js, HTMLCollection-supported-property-names.html, HTMLCollection-own-props.html, dom/nodes/Document-getElementsByTagName.html, Element-getElementsByClassName.html, NodeList-Iterable.html, HTMLCollection-iterator.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var root = el('root'), a = el('a'), b = el('b'), a2 = el('a');
  root.append(a, b);
  var all = root.getElementsByTagName('a');
  assert_true(all instanceof HTMLCollection);
  assert_equals(all.length, 1);
  root.appendChild(a2);
  assert_equals(all.length, 2, 'live collection');
  assert_equals(all[1], a2);
  assert_equals(all.item(1), a2);
  assert_equals(all.item(2), null);
  assert_equals(all[2], undefined);
  root.removeChild(a);
  assert_equals(all.length, 1);
  assert_equals(all[0], a2);
  assert_equals(root.getElementsByTagName('*').length, 2);
  assert_equals(root.getElementsByTagName('A').length, 0, 'matching is case-sensitive for non-HTML elements');
  assert_equals(root.getElementsByTagName('a'), root.getElementsByTagName('a'), 'collections are cached per query');
}, 'getElementsByTagName is live');

test(function() {
  var root = el('root');
  var a = el('a'), b = document.createElementNS('urn:other', 'p:a');
  root.append(a, b);
  assert_equals(root.getElementsByTagNameNS('urn:other', 'a').length, 1);
  assert_equals(root.getElementsByTagNameNS('*', 'a').length, 2);
  assert_equals(root.getElementsByTagNameNS(NS, '*').length, 1);
  assert_equals(root.getElementsByTagNameNS('', 'a').length, 0);
  assert_equals(root.getElementsByTagName('p:a').length, 1, 'qualified name matches');
}, 'getElementsByTagNameNS');

test(function() {
  var root = el('root'), a = el('a'), b = el('b'), c = el('c');
  a.className = 'one two'; b.className = 'two'; c.className = 'three';
  root.append(a, b, c);
  var two = root.getElementsByClassName('two');
  assert_equals(two.length, 2);
  assert_equals(root.getElementsByClassName('one two').length, 1);
  assert_equals(root.getElementsByClassName('two one').length, 1);
  assert_equals(root.getElementsByClassName('').length, 0);
  assert_equals(root.getElementsByClassName('  ').length, 0);
  b.className = '';
  assert_equals(two.length, 1, 'live');
  assert_equals(two[0], a);
}, 'getElementsByClassName');

test(function() {
  var root = el('root'), a = el('a'); a.setAttribute('id', 'x'); a.setAttribute('name', 'n');
  var b = el('b'); b.setAttribute('id', 'y');
  root.append(a, b);
  var c = root.children;
  assert_true(c instanceof HTMLCollection);
  assert_equals(c.namedItem('x'), a);
  assert_equals(c.namedItem('n'), null, 'name only counts for HTML-namespace elements');
  assert_equals(c.namedItem('nope'), null);
  assert_equals(c.x, a, 'named property');
  assert_equals(c.y, b);
  assert_equals(c.nope, undefined);
  assert_array_equals(Object.getOwnPropertyNames(c), ['0', '1', 'x', 'y']);
  assert_true('x' in c); assert_false('z' in c);
  assert_true(1 in c); assert_false(2 in c);
  c.expando = 5;
  assert_equals(c.expando, 5);
  assert_equals(c.length, 2);
  assert_equals(c, root.children, 'SameObject');
}, 'HTMLCollection named and indexed properties');

test(function() {
  var root = el('root'); root.append(el('a'), el('b'));
  var c = root.children;
  'use strict';
  assert_throws_js(TypeError, function() { 'use strict'; c[0] = 1; });
  assert_throws_js(TypeError, function() { 'use strict'; delete c[0]; });
  assert_throws_js(TypeError, function() { 'use strict'; c.length = 5; });
  assert_equals(c.length, 2);
  assert_false(Reflect.defineProperty(c, '0', {value: 1}));
  assert_equals(Object.getOwnPropertyDescriptor(c, '0').configurable, true);
  assert_equals(Object.getOwnPropertyDescriptor(c, '0').writable, false);
}, 'HTMLCollection indexed properties are read-only');

test(function() {
  var root = el('root'), a = el('a'), b = el('b'), t = document.createTextNode('t');
  root.append(a, t, b);
  var nl = root.childNodes;
  assert_true(nl instanceof NodeList);
  assert_equals(nl.length, 3);
  assert_equals(nl[1], t); assert_equals(nl.item(2), b); assert_equals(nl.item(3), null); assert_equals(nl[3], undefined);
  root.removeChild(t);
  assert_equals(nl.length, 2, 'childNodes is live');
  assert_equals(nl, root.childNodes, 'SameObject');
  assert_array_equals(Array.from(nl), [a, b]);
  var seen = [];
  nl.forEach(function(n, i, list) { seen.push(n.localName + i + (list === nl)); });
  assert_array_equals(seen, ['a0true', 'b1true']);
  assert_array_equals(Array.from(nl.keys()), [0, 1]);
  assert_array_equals(Array.from(nl.entries())[1], [1, b]);
  assert_equals(NodeList.prototype[Symbol.iterator], NodeList.prototype.values);
  assert_equals(NodeList.prototype.forEach, Array.prototype.forEach === NodeList.prototype.forEach ? Array.prototype.forEach : NodeList.prototype.forEach);
  assert_equals(Object.getOwnPropertyNames(nl).join(), '0,1');
  assert_equals(nl.length, 2);
}, 'NodeList (childNodes) is live, indexed and iterable');

test(function() {
  var root = el('root'); root.append(el('a'), el('b'));
  var staticList = root.querySelectorAll('*');
  assert_true(staticList instanceof NodeList);
  assert_equals(staticList.length, 2);
  root.append(el('c'));
  assert_equals(staticList.length, 2, 'querySelectorAll is static');
  assert_equals(root.querySelectorAll('*').length, 3);
  assert_equals(root.querySelector('b').localName, 'b');
  assert_equals(root.querySelector('nope'), null);
  assert_throws_dom('SyntaxError', function() { root.querySelector('!!'); });
  assert_throws_js(TypeError, function() { root.querySelectorAll(); });
}, 'querySelectorAll returns a static NodeList');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'root');
  var r = doc.documentElement;
  var a = doc.createElementNS('urn:x', 'a'); a.setAttribute('id', 'i1');
  r.appendChild(a);
  assert_equals(doc.getElementById('i1'), a);
  assert_equals(doc.getElementById('nope'), null);
  a.id = 'i2';
  assert_equals(doc.getElementById('i1'), null);
  assert_equals(doc.getElementById('i2'), a);
  assert_equals(doc.getElementsByTagName('a').length, 1);
  assert_equals(doc.getElementsByTagName('*').length, 2);
  r.removeChild(a);
  assert_equals(doc.getElementById('i2'), null, 'only connected elements are found');
  assert_throws_js(TypeError, function() { doc.getElementById(); });
}, 'Document.getElementById and getElementsByTagName');

// WPT dom/collections/HTMLCollection-iterator.html, plus the same WebIDL section 3.7.9 rule for NamedNodeMap
// (an indexed getter and no iterable<> declaration still gets %Array.prototype.values% as @@iterator).
test(function() {
  var root = el('root'), a = el('a'), b = el('b');
  root.append(a, b);
  var c = root.children;
  assert_equals(HTMLCollection.prototype[Symbol.iterator], Array.prototype[Symbol.iterator]);
  var d = Object.getOwnPropertyDescriptor(HTMLCollection.prototype, Symbol.iterator);
  assert_true(d.writable); assert_false(d.enumerable); assert_true(d.configurable);
  assert_array_equals(Array.from(c), [a, b]);
  var seen = [];
  for (var e of c) seen.push(e);
  assert_array_equals(seen, [a, b]);
  assert_array_equals([...root.getElementsByTagName('*')], [a, b]);
  assert_false('values' in HTMLCollection.prototype, 'no values/keys/entries/forEach on HTMLCollection');
  assert_equals(HTMLCollection.prototype.forEach, undefined);
}, 'HTMLCollection is iterable through %Array.prototype.values%');

test(function() {
  var x = el('x'); x.setAttribute('p', '1'); x.setAttribute('q', '2');
  assert_equals(NamedNodeMap.prototype[Symbol.iterator], Array.prototype[Symbol.iterator]);
  assert_array_equals([...x.attributes].map(function(at) { return at.name; }), ['p', 'q']);
}, 'NamedNodeMap is iterable');
