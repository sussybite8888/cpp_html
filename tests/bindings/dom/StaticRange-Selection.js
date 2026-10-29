// Hand-ported from web-platform-tests/wpt dom/ranges/StaticRange-constructor.html, selection/*.html (Selection-API essentials) at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var t = document.createTextNode('abc'), e = el();
  var sr = new StaticRange({startContainer: t, startOffset: 1, endContainer: t, endOffset: 3});
  assert_true(sr instanceof AbstractRange);
  assert_equals(sr.startContainer, t); assert_equals(sr.startOffset, 1);
  assert_equals(sr.endContainer, t); assert_equals(sr.endOffset, 3);
  assert_false(sr.collapsed);
  assert_true(new StaticRange({startContainer: e, startOffset: 5, endContainer: e, endOffset: 5}).collapsed,
              'offsets are not validated against the node');
  assert_throws_js(TypeError, function() { new StaticRange(); });
  assert_throws_js(TypeError, function() { new StaticRange({startContainer: t}); });
  assert_throws_js(TypeError, function() { new StaticRange({startContainer: t, startOffset: 0, endContainer: t}); });
  assert_throws_dom('InvalidNodeTypeError', function() {
    new StaticRange({startContainer: document.implementation.createDocumentType('a', '', ''), startOffset: 0, endContainer: t, endOffset: 0});
  });
  // static ranges do not follow mutations
  var host = el(); host.appendChild(t);
  var s2 = new StaticRange({startContainer: t, startOffset: 3, endContainer: t, endOffset: 3});
  t.data = 'a';
  assert_equals(s2.startOffset, 3);
}, 'StaticRange');

test(function() {
  var s = document.getSelection();
  assert_true(s instanceof Selection);
  assert_equals(s, window.getSelection ? window.getSelection() : s);
  assert_equals(s, document.getSelection(), 'one Selection per document');
  assert_equals(s.rangeCount, 0); assert_true(s.isCollapsed);
  assert_equals(s.type, 'None');
  assert_equals(s.anchorNode, null); assert_equals(s.focusNode, null);
  assert_equals(s.getRangeAt === undefined, false);
  assert_throws_dom('IndexSizeError', function() { s.getRangeAt(0); });
  assert_equals(s.toString(), '');
}, 'Selection of an empty document');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'root');
  var root = doc.documentElement;
  var t = doc.createTextNode('hello world'); root.appendChild(t);
  var s = doc.getSelection();
  var r = doc.createRange(); r.setStart(t, 2); r.setEnd(t, 7);
  s.addRange(r);
  assert_equals(s.rangeCount, 1);
  assert_equals(s.type, 'Range');
  assert_equals(s.anchorNode, t); assert_equals(s.anchorOffset, 2); assert_equals(s.focusOffset, 7);
  assert_false(s.isCollapsed);
  assert_equals(s.getRangeAt(0), r);
  assert_equals(s.toString(), 'llo w');
  s.collapseToEnd();
  assert_true(s.isCollapsed); assert_equals(s.type, 'Caret'); assert_equals(s.anchorOffset, 7);
  s.setBaseAndExtent(t, 1, t, 4);
  assert_equals(s.anchorOffset, 1); assert_equals(s.focusOffset, 4);
  s.setBaseAndExtent(t, 6, t, 3);
  assert_equals(s.anchorOffset, 6); assert_equals(s.focusOffset, 3); assert_equals(s.direction, 'backward');
  s.extend(t, 8);
  assert_equals(s.focusOffset, 8);
  s.removeAllRanges();
  assert_equals(s.rangeCount, 0);
  s.selectAllChildren(root);
  assert_equals(s.toString(), 'hello world');
  s.empty(); assert_equals(s.rangeCount, 0);
  s.collapse(t, 3); assert_equals(s.type, 'Caret');
  s.removeRange(s.getRangeAt(0)); assert_equals(s.rangeCount, 0);
  assert_throws_dom('NotFoundError', function() { s.removeRange(r); });
  assert_throws_js(TypeError, function() { s.addRange(null); });
  s.collapse(null); assert_equals(s.rangeCount, 0);
}, 'Selection API: ranges, anchors and focus');

test(function() {
  var doc = document.implementation.createDocument('urn:x', 'root');
  var t = doc.createTextNode('abc'); doc.documentElement.appendChild(t);
  var s = doc.getSelection();
  s.setBaseAndExtent(t, 0, t, 3);
  assert_true(s.containsNode(t, true));
  assert_true(s.containsNode(doc.documentElement, true));
  assert_false(s.containsNode(doc.documentElement, false));
  var comp = s.getComposedRanges ? s.getComposedRanges({shadowRoots: []}) : [];
  assert_equals(comp.length, 1);
  assert_true(comp[0] instanceof StaticRange);
  s.deleteFromDocument();
  assert_equals(t.data, '');
}, 'Selection: containsNode, getComposedRanges and deleteFromDocument');
