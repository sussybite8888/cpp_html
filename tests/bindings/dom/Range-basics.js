// Hand-ported from web-platform-tests/wpt dom/ranges/Range-attributes.html, Range-set.html, Range-collapse.html, Range-selectNode.html, Range-comparePoint.html, Range-isPointInRange.html, Range-intersectsNode.html, Range-compareBoundaryPoints.html, Range-cloneRange.html, Range-constructor.html, Range-detach.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function fixture() {
  // <root><a>"abcdef"</a><b><c/></b>"tail"</root>
  var root = el('root'), a = el('a'), b = el('b'), c = el('c');
  var abc = document.createTextNode('abcdef'), tail = document.createTextNode('tail');
  a.appendChild(abc); b.appendChild(c); root.append(a, b, tail);
  return {root: root, a: a, b: b, c: c, abc: abc, tail: tail};
}

test(function() {
  var r = new Range();
  assert_equals(r.startContainer, document); assert_equals(r.startOffset, 0);
  assert_equals(r.endContainer, document); assert_equals(r.endOffset, 0);
  assert_true(r.collapsed);
  assert_equals(r.commonAncestorContainer, document);
  assert_true(r instanceof AbstractRange);
  assert_equals(Range.START_TO_START, 0); assert_equals(Range.START_TO_END, 1);
  assert_equals(Range.END_TO_END, 2); assert_equals(Range.END_TO_START, 3);
}, 'Range constructor and constants');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 2);
  assert_equals(r.startContainer, f.abc); assert_equals(r.startOffset, 2);
  assert_equals(r.endContainer, f.abc); assert_equals(r.endOffset, 2, 'setting start after end collapses to start');
  r.setEnd(f.tail, 3);
  assert_equals(r.endContainer, f.tail);
  assert_false(r.collapsed);
  assert_equals(r.commonAncestorContainer, f.root);
  r.setEnd(f.a, 0);
  assert_equals(r.startContainer, f.a, 'setting end before start collapses to end');
  assert_equals(r.startOffset, 0);
  assert_throws_dom('IndexSizeError', function() { r.setStart(f.abc, 7); });
  assert_throws_dom('IndexSizeError', function() { r.setEnd(f.root, 4); });
  assert_throws_dom('InvalidNodeTypeError', function() { r.setStart(document.implementation.createDocumentType('x', '', ''), 0); });
  assert_throws_js(TypeError, function() { r.setStart(null, 0); });
  assert_throws_js(TypeError, function() { r.setStart(f.a); });
  r.setStartBefore(f.b); assert_equals(r.startContainer, f.root); assert_equals(r.startOffset, 1);
  r.setStartAfter(f.b); assert_equals(r.startOffset, 2);
  r.setEndBefore(f.tail); assert_equals(r.endOffset, 2);
  r.setEndAfter(f.tail); assert_equals(r.endOffset, 3);
  assert_throws_dom('InvalidNodeTypeError', function() { r.setStartBefore(el()); });
}, 'setStart, setEnd and relatives');

test(function() {
  var f = fixture(), r = new Range();
  r.selectNode(f.b);
  assert_equals(r.startContainer, f.root); assert_equals(r.startOffset, 1); assert_equals(r.endOffset, 2);
  r.selectNodeContents(f.b);
  assert_equals(r.startContainer, f.b); assert_equals(r.startOffset, 0); assert_equals(r.endOffset, 1);
  r.selectNodeContents(f.abc);
  assert_equals(r.endOffset, 6);
  r.collapse(); assert_true(r.collapsed); assert_equals(r.startOffset, 6);
  r.selectNodeContents(f.abc); r.collapse(true); assert_equals(r.endOffset, 0);
  assert_throws_dom('InvalidNodeTypeError', function() { r.selectNode(document); });
  assert_throws_dom('InvalidNodeTypeError', function() { r.selectNodeContents(document.implementation.createDocumentType('x', '', '')); });
  assert_throws_dom('InvalidNodeTypeError', function() { r.selectNode(el()); }, 'a node without parent');
}, 'selectNode, selectNodeContents and collapse');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 1); r.setEnd(f.tail, 2);
  assert_equals(r.comparePoint(f.abc, 0), -1);
  assert_equals(r.comparePoint(f.abc, 1), 0);
  assert_equals(r.comparePoint(f.b, 0), 0);
  assert_equals(r.comparePoint(f.tail, 2), 0);
  assert_equals(r.comparePoint(f.tail, 3), 1);
  assert_true(r.isPointInRange(f.c, 0)); assert_false(r.isPointInRange(f.abc, 0));
  assert_false(r.isPointInRange(el(), 0), 'a point in another tree is not in range');
  assert_throws_dom('WrongDocumentError', function() { r.comparePoint(el(), 0); });
  assert_throws_dom('IndexSizeError', function() { r.comparePoint(f.abc, 100); });
  assert_throws_dom('WrongDocumentError', function() { r.comparePoint(document.implementation.createDocumentType('x', '', ''), 0); }, 'the root check comes first');
  assert_true(r.intersectsNode(f.b)); assert_true(r.intersectsNode(f.a)); assert_true(r.intersectsNode(f.root));
  assert_false(r.intersectsNode(el())); 
  var r2 = new Range(); r2.setStart(f.b, 0); r2.setEnd(f.b, 1);
  assert_false(r2.intersectsNode(f.a)); assert_true(r2.intersectsNode(f.tail) === false);
}, 'comparePoint, isPointInRange and intersectsNode');

test(function() {
  var f = fixture();
  var r1 = new Range(), r2 = new Range();
  r1.setStart(f.abc, 1); r1.setEnd(f.abc, 4);
  r2.setStart(f.abc, 2); r2.setEnd(f.tail, 1);
  assert_equals(r1.compareBoundaryPoints(Range.START_TO_START, r2), -1);
  assert_equals(r1.compareBoundaryPoints(Range.START_TO_END, r2), 1);
  assert_equals(r1.compareBoundaryPoints(Range.END_TO_END, r2), -1);
  assert_equals(r1.compareBoundaryPoints(Range.END_TO_START, r2), -1);
  assert_equals(r1.compareBoundaryPoints(Range.START_TO_START, r1), 0);
  assert_throws_dom('NotSupportedError', function() { r1.compareBoundaryPoints(4, r2); });
  assert_throws_dom('WrongDocumentError', function() { var o = el(), r3 = new Range(); r3.selectNodeContents(o); r1.compareBoundaryPoints(0, r3); });
  assert_throws_js(TypeError, function() { r1.compareBoundaryPoints(0); });
  assert_throws_js(TypeError, function() { r1.compareBoundaryPoints(0, {}); });
}, 'compareBoundaryPoints');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 1); r.setEnd(f.tail, 2);
  var c = r.cloneRange();
  assert_not_equals(c, r);
  assert_equals(c.startContainer, f.abc); assert_equals(c.endOffset, 2);
  c.setStart(f.a, 0);
  assert_equals(r.startContainer, f.abc, 'independent');
  r.detach();
  assert_equals(r.startContainer, f.abc, 'detach is a no-op');
  assert_equals(r.toString(), 'bcdefta');
}, 'cloneRange, detach and toString');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.a, 0); r.setEnd(f.b, 1);
  f.root.removeChild(f.a);
  assert_equals(r.startContainer, f.root, 'live range: start moves to where the removed node was');
  assert_equals(r.startOffset, 0);
  assert_equals(r.endContainer, f.b);
  f.root.insertBefore(el('z'), f.b);
  assert_equals(r.startOffset, 0);
  var r2 = new Range(); r2.setStart(f.root, 1); r2.setEnd(f.root, 2);
  f.root.insertBefore(el('y'), f.root.firstChild);
  assert_equals(r2.startOffset, 2); assert_equals(r2.endOffset, 3, 'boundary points after an insertion shift');
  f.abc.data = 'xyz';
  var r3 = new Range(); r3.setStart(f.abc, 2);
  f.abc.replaceData(0, 1, '');
  assert_equals(r3.startOffset, 1);
}, 'Ranges are live');
