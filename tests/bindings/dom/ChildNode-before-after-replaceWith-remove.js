// Hand-ported from web-platform-tests/wpt dom/nodes/ChildNode-before.html,ChildNode-after.html,ChildNode-replaceWith.html,ChildNode-remove.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var p = el(), a = el('a'), c = el('c');
  p.append(a, c);
  a.after(el('b'), 'txt');
  assert_equals(p.childNodes.length, 4);
  assert_equals(p.childNodes[1].localName, 'b');
  assert_equals(p.childNodes[2].data, 'txt');
  assert_equals(p.lastChild, c);
  c.before('x');
  assert_equals(p.childNodes[3].data, 'x');
  assert_equals(p.childNodes[4], c);
  a.before();
  a.after();
  assert_equals(p.childNodes.length, 5);
}, 'before and after');

test(function() {
  // ChildNode-before.html "Passing the viable previous sibling": the reference is computed after removal
  var p = el(), a = el('a'), b = el('b'), c = el('c');
  p.append(a, b, c);
  b.before(a);
  assert_array_equals(Array.from(p.childNodes), [a, b, c]);
  b.after(c);
  assert_array_equals(Array.from(p.childNodes), [a, b, c]);
  c.before(b, a);
  assert_array_equals(Array.from(p.childNodes), [b, a, c]);
}, 'before and after with siblings among the arguments');

test(function() {
  var orphan = el();
  orphan.before(el('x')); orphan.after(el('y')); orphan.replaceWith(el('z'));
  assert_equals(orphan.parentNode, null);
  orphan.remove();
  var t = document.createTextNode('t');
  t.before('q'); t.after('r');
  assert_equals(t.parentNode, null);
}, 'before, after, replaceWith with no parent do nothing');

test(function() {
  var p = el(), a = el('a'), b = el('b');
  p.append(a, b);
  a.replaceWith('one', el('two'));
  assert_equals(p.childNodes.length, 3);
  assert_equals(p.firstChild.data, 'one');
  assert_equals(a.parentNode, null);
  b.replaceWith(b);
  assert_equals(p.lastChild, b);
  var p2 = el(), x = el('x'), y = el('y');
  p2.append(x, y);
  x.replaceWith(y);
  assert_array_equals(Array.from(p2.childNodes), [y]);
  y.replaceWith();
  assert_equals(p2.childNodes.length, 0);
}, 'replaceWith');

test(function() {
  var p = el(), a = el('a');
  p.appendChild(a);
  assert_equals(a.remove(), undefined);
  assert_equals(p.childNodes.length, 0);
  a.remove();
  var t = document.createTextNode('x'); p.appendChild(t); t.remove(); assert_equals(t.parentNode, null);
  var c = document.createComment('x'); p.appendChild(c); c.remove(); assert_equals(p.childNodes.length, 0);
}, 'remove');

test(function() {
  var doc = document.implementation.createDocument(null, null);
  var a = doc.createElement('a');
  doc.appendChild(a);
  assert_throws_dom('HierarchyRequestError', function() { a.after(doc.createElement('b')); });
  a.after(doc.createComment('c'));
  assert_equals(doc.childNodes.length, 2);
}, 'ChildNode methods validate against the parent');

test(function() {
  // ChildNode is also on DocumentType
  var doc = document.implementation.createDocument(null, null);
  var dt = document.implementation.createDocumentType('x', '', '');
  var d = doc.importNode ? doc : doc;
  var own = doc.implementation.createDocumentType('x', '', '');
  doc.appendChild(own);
  own.after(doc.createElement('e'));
  assert_equals(doc.documentElement.localName, 'e');
  own.remove();
  assert_equals(doc.doctype, null);
}, 'ChildNode on DocumentType');
