// Hand-ported from web-platform-tests/wpt dom/nodes/ParentNode-append.html,ParentNode-prepend.html,ParentNode-replaceChildren.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var p = el(), a = el('a');
  p.append(a, 'text', el('b'), 7);
  assert_equals(p.childNodes.length, 4);
  assert_equals(p.childNodes[1].nodeType, Node.TEXT_NODE);
  assert_equals(p.childNodes[1].data, 'text');
  assert_equals(p.childNodes[3].data, '7');
  assert_equals(p.append(), undefined);
  assert_equals(p.childNodes.length, 4);
}, 'append: nodes and strings, returns undefined');

test(function() {
  var p = el(), a = el('a'), b = el('b');
  p.appendChild(a);
  p.prepend(b, 'first');
  assert_equals(p.firstChild, b);
  assert_equals(p.childNodes[1].data, 'first');
  assert_equals(p.lastChild, a);
  p.prepend();
  assert_equals(p.childNodes.length, 3);
}, 'prepend inserts before the first child');

test(function() {
  var p = el(), a = el('a'), b = el('b'), c = el('c');
  p.append(a, b);
  p.append(b, a); // moves
  assert_array_equals(Array.from(p.childNodes), [b, a]);
  var f = document.createDocumentFragment(); f.append(c);
  p.append(f);
  assert_equals(p.lastChild, c);
}, 'append of existing children and fragments');

test(function() {
  var p = el();
  p.append(null, undefined);
  assert_equals(p.textContent, 'nullundefined', 'non-Node arguments are converted to strings');
  assert_throws_dom('HierarchyRequestError', function() { p.append(p); });
  var child = el(); p.appendChild(child);
  assert_throws_dom('HierarchyRequestError', function() { child.append(p); });
  assert_throws_dom('HierarchyRequestError', function() { p.append(document.implementation.createDocument(null, null)); });
}, 'append: conversion and hierarchy errors');

test(function() {
  var p = el(), a = el('a'), b = el('b');
  p.append(a, b);
  p.replaceChildren(el('c'), 'x');
  assert_equals(p.childNodes.length, 2);
  assert_equals(p.firstChild.localName, 'c');
  assert_equals(a.parentNode, null);
  p.replaceChildren();
  assert_equals(p.childNodes.length, 0);
}, 'replaceChildren');

test(function() {
  var p = el(), a = el('a');
  p.append(a);
  assert_throws_dom('HierarchyRequestError', function() { p.replaceChildren(p); });
  assert_equals(p.firstChild, a, 'a failed replaceChildren leaves the children untouched');
  // the new content may include existing children
  p.replaceChildren(a, 'y');
  assert_equals(p.firstChild, a);
  assert_equals(p.childNodes.length, 2);
}, 'replaceChildren validates before removing');

test(function() {
  var doc = document.implementation.createDocument(null, null);
  doc.append(doc.createElement('a'));
  assert_equals(doc.childElementCount, 1);
  assert_throws_dom('HierarchyRequestError', function() { doc.append(doc.createElement('b')); });
  assert_throws_dom('HierarchyRequestError', function() { doc.prepend('text'); });
  // DOM section 4.2.6 replaceChildren: validity is ensured against the *current* children, so an Element cannot
  // replace the document element in one call.
  assert_throws_dom('HierarchyRequestError', function() { doc.replaceChildren(doc.createElement('c')); });
  doc.replaceChildren();
  assert_equals(doc.childNodes.length, 0);
  doc.replaceChildren(doc.createElement('c'));
  assert_equals(doc.documentElement.localName, 'c');
}, 'ParentNode methods on a Document');

test(function() {
  var p = el(), a = el('a'), b = el('b');
  p.append('t1', a, 't2', b);
  assert_equals(p.childElementCount, 2);
  assert_equals(p.firstElementChild, a);
  assert_equals(p.lastElementChild, b);
  assert_equals(p.children.length, 2);
  assert_equals(a.nextElementSibling, b);
  assert_equals(b.previousElementSibling, a);
  assert_equals(a.previousElementSibling, null);
  var t = p.childNodes[2];
  assert_equals(t.nextElementSibling, b);
  assert_equals(t.previousElementSibling, a);
}, 'childElementCount, first/lastElementChild and sibling element accessors');
