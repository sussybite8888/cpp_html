// Hand-ported from web-platform-tests/wpt dom/nodes/Node-normalize.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2 (WPT is not vendored; the assertions that apply to
// this engine are kept, the page scaffolding is replaced by a detached tree built from plain DOM elements).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var e = el();
  e.appendChild(document.createTextNode('a'));
  e.appendChild(document.createTextNode(''));
  e.appendChild(document.createTextNode('b'));
  e.appendChild(el('x'));
  e.appendChild(document.createTextNode(''));
  e.appendChild(document.createTextNode('c'));
  e.appendChild(document.createTextNode('d'));
  assert_equals(e.childNodes.length, 7);
  e.normalize();
  assert_equals(e.childNodes.length, 3);
  assert_equals(e.firstChild.data, 'ab');
  assert_equals(e.lastChild.data, 'cd');
}, 'normalize merges adjacent text nodes and removes empty ones');

test(function() {
  var e = el(); var inner = el('i');
  inner.appendChild(document.createTextNode('1')); inner.appendChild(document.createTextNode('2'));
  e.appendChild(inner);
  e.normalize();
  assert_equals(inner.childNodes.length, 1);
  assert_equals(inner.firstChild.data, '12');
}, 'normalize recurses');

test(function() {
  var e = el(); var t1 = document.createTextNode('foo'), t2 = document.createTextNode('bar');
  e.appendChild(t1); e.appendChild(t2);
  var r = document.createRange();
  r.setStart(t2, 1); r.setEnd(t2, 2);
  e.normalize();
  assert_equals(r.startContainer, t1);
  assert_equals(r.startOffset, 4);
  assert_equals(r.endContainer, t1);
  assert_equals(r.endOffset, 5);
}, 'normalize adjusts live ranges');

test(function() {
  var e = el(); e.appendChild(document.createTextNode('')); e.appendChild(document.createComment('c'));
  e.normalize();
  assert_equals(e.childNodes.length, 1);
  assert_equals(e.firstChild.nodeType, Node.COMMENT_NODE);
  var t = document.createTextNode('keep'); t.normalize(); assert_equals(t.data, 'keep');
}, 'normalize leaves non-text nodes alone');
