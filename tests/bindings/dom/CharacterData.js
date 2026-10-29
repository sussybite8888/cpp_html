// Hand-ported from web-platform-tests/wpt dom/nodes/CharacterData-appendData.html, CharacterData-deleteData.html, CharacterData-insertData.html, CharacterData-replaceData.html, CharacterData-substringData.html, CharacterData-surrogates.html, Text-splitText.html, Text-wholeText.html, Comment-constructor.html, Text-constructor.html, ProcessingInstruction.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function nodes() {
  return [document.createTextNode('test'), document.createComment('test'), document.createProcessingInstruction('t', 'test')];
}

test(function() {
  nodes().forEach(function(n) {
    assert_equals(n.length, 4);
    n.appendData('ing'); assert_equals(n.data, 'testing'); assert_equals(n.length, 7);
    n.appendData(''); assert_equals(n.data, 'testing');
    n.appendData(1); assert_equals(n.data, 'testing1');
    assert_throws_js(TypeError, function() { n.appendData(); });
    n.appendData(null); assert_equals(n.data, 'testing1null');
  });
}, 'appendData');

test(function() {
  nodes().forEach(function(n) {
    n.insertData(0, 'AB'); assert_equals(n.data, 'ABtest');
    n.insertData(6, 'Z'); assert_equals(n.data, 'ABtestZ');
    n.insertData(3, '-'); assert_equals(n.data, 'ABt-estZ');
    assert_throws_dom('IndexSizeError', function() { n.insertData(9, 'x'); });
    assert_throws_dom('IndexSizeError', function() { n.insertData(-1, 'x'); }, 'negative converts to a large unsigned');
    assert_throws_js(TypeError, function() { n.insertData(0); });
  });
}, 'insertData');

test(function() {
  nodes().forEach(function(n) {
    n.deleteData(1, 2); assert_equals(n.data, 'tt');
    n.deleteData(0, 100); assert_equals(n.data, '');
    assert_throws_dom('IndexSizeError', function() { n.deleteData(1, 1); });
    n.deleteData(0, 0);
  });
  var t = document.createTextNode('abcdef');
  t.deleteData(2, 0); assert_equals(t.data, 'abcdef');
  t.deleteData(6, 5); assert_equals(t.data, 'abcdef', 'offset == length is allowed');
  assert_throws_dom('IndexSizeError', function() { t.deleteData(7, 1); });
  assert_throws_js(TypeError, function() { t.deleteData(1); });
}, 'deleteData');

test(function() {
  nodes().forEach(function(n) {
    n.replaceData(1, 2, 'XYZ'); assert_equals(n.data, 'tXYZt');
    n.replaceData(0, 0, '>'); assert_equals(n.data, '>tXYZt');
    n.replaceData(5, 100, '!'); assert_equals(n.data, '>tXYZ!');
    n.replaceData(6, 0, '#'); assert_equals(n.data, '>tXYZ!#');
    assert_throws_dom('IndexSizeError', function() { n.replaceData(8, 0, ''); });
    assert_throws_js(TypeError, function() { n.replaceData(0, 0); });
  });
}, 'replaceData');

test(function() {
  nodes().forEach(function(n) {
    assert_equals(n.substringData(1, 2), 'es');
    assert_equals(n.substringData(0, 4), 'test');
    assert_equals(n.substringData(2, 100), 'st');
    assert_equals(n.substringData(4, 1), '');
    assert_equals(n.substringData(1, 0), '');
    assert_throws_dom('IndexSizeError', function() { n.substringData(5, 1); });
    assert_throws_js(TypeError, function() { n.substringData(0); });
    assert_equals(n.substringData(1, 4294967295), 'est', 'count is unsigned long');
  });
}, 'substringData');

test(function() {
  // CharacterData-surrogates: offsets count UTF-16 code units
  var t = document.createTextNode('😀x');
  assert_equals(t.length, 3);
  assert_equals(t.substringData(1, 1), '\uDE00');
  t.deleteData(1, 1);
  assert_equals(t.data, '\uD83Dx');
  t.insertData(1, '\uDE00');
  assert_equals(t.data, '😀x');
}, 'Offsets count UTF-16 code units');

test(function() {
  var parent = el(); var t = document.createTextNode('abcdef');
  parent.append(t);
  var r = document.createRange();
  r.setStart(t, 2); r.setEnd(t, 5);
  var tail = t.splitText(3);
  assert_equals(t.data, 'abc'); assert_equals(tail.data, 'def');
  assert_equals(t.nextSibling, tail); assert_equals(tail.parentNode, parent);
  assert_equals(r.startContainer, t); assert_equals(r.startOffset, 2);
  assert_equals(r.endContainer, tail); assert_equals(r.endOffset, 2, 'ranges past the split move to the new node');
  assert_equals(t.splitText(3).data, '', 'splitting at the end gives an empty node');
  assert_throws_dom('IndexSizeError', function() { t.splitText(4); });
  assert_throws_js(TypeError, function() { t.splitText(); });
  var orphan = document.createTextNode('xy'); var o2 = orphan.splitText(1);
  assert_equals(o2.parentNode, null); assert_equals(orphan.data, 'x');
}, 'Text.splitText');

test(function() {
  var p = el(); var a = document.createTextNode('a'), b = document.createTextNode('b'), c = document.createTextNode('c');
  var e = el('e'); var d = document.createTextNode('d');
  p.append(a, b, e, c, d);
  assert_equals(a.wholeText, 'ab'); assert_equals(b.wholeText, 'ab');
  assert_equals(c.wholeText, 'cd'); assert_equals(d.wholeText, 'cd');
  p.insertBefore(document.createComment('x'), d);
  assert_equals(c.wholeText, 'c', 'comments split the text run');
  assert_equals(d.wholeText, 'd');
  assert_equals(document.createTextNode('solo').wholeText, 'solo');
}, 'Text.wholeText');

test(function() {
  var t = new Text('hi'); assert_equals(t.data, 'hi'); assert_equals(t.ownerDocument, document);
  assert_equals(new Text().data, ''); assert_equals(new Text(undefined).data, '');
  assert_equals(new Text(null).data, 'null'); assert_equals(new Text(5).data, '5');
  var c = new Comment('cc'); assert_equals(c.data, 'cc'); assert_equals(new Comment().data, '');
  assert_true(c instanceof CharacterData);
  assert_throws_js(TypeError, function() { Text('x'); }, 'constructors need new');
  assert_throws_js(TypeError, function() { Comment(); });
  var pi = new ProcessingInstruction('target', 'data'); void pi;
}, 'Text and Comment constructors');
