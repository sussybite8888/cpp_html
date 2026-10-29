// Hand-ported from web-platform-tests/wpt dom/ranges/Range-cloneContents.html, Range-extractContents.html, Range-deleteContents.html, Range-insertNode.html, Range-surroundContents.html, Range-toString.html, Range-mutations-*.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function fixture() {
  var root = el('root'), a = el('a'), b = el('b'), c = el('c');
  var abc = document.createTextNode('abcdef'), tail = document.createTextNode('tail');
  a.appendChild(abc); b.appendChild(c); root.append(a, b, tail);
  return {root: root, a: a, b: b, c: c, abc: abc, tail: tail};
}
function ser(n) {
  if (n.nodeType === Node.TEXT_NODE) return JSON.stringify(n.data);
  var s = '<' + n.localName + '>';
  for (var k = n.firstChild; k; k = k.nextSibling) s += ser(k);
  return s + '</' + n.localName + '>';
}
function serKids(n) { return Array.from(n.childNodes).map(ser).join(''); }

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 2); r.setEnd(f.tail, 2);
  var frag = r.cloneContents();
  assert_true(frag instanceof DocumentFragment);
  assert_equals(serKids(frag), '<a>"cdef"</a><b><c></c></b>"ta"');
  assert_equals(serKids(f.root), '<a>"abcdef"</a><b><c></c></b>"tail"', 'the tree is not modified');
  var r2 = new Range(); r2.setStart(f.abc, 1); r2.setEnd(f.abc, 3);
  assert_equals(serKids(r2.cloneContents()), '"bc"');
  r2.collapse();
  assert_equals(r2.cloneContents().childNodes.length, 0);
}, 'cloneContents');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 2); r.setEnd(f.tail, 2);
  var frag = r.extractContents();
  assert_equals(serKids(frag), '<a>"cdef"</a><b><c></c></b>"ta"');
  assert_equals(serKids(f.root), '<a>"ab"</a>"il"');
  assert_true(r.collapsed);
  assert_equals(r.startContainer, f.root); assert_equals(r.startOffset, 1, 'the range collapses to the new boundary');
}, 'extractContents');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 2); r.setEnd(f.b, 1);
  r.deleteContents();
  assert_equals(serKids(f.root), '<a>"ab"</a><b></b>"tail"');
  assert_true(r.collapsed);
  var r2 = new Range(); r2.selectNodeContents(f.root); r2.deleteContents();
  assert_equals(f.root.childNodes.length, 0);
  var t = document.createTextNode('xyz'); var rt = new Range(); rt.setStart(t, 1); rt.setEnd(t, 2); rt.deleteContents();
  assert_equals(t.data, 'xz');
}, 'deleteContents');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 2); r.collapse(true);
  var n = el('ins');
  r.insertNode(n);
  assert_equals(serKids(f.root), '<a>"ab"<ins></ins>"cdef"</a><b><c></c></b>"tail"');
  assert_equals(r.startContainer, f.abc); assert_equals(r.startOffset, 2, 'the start stays in the text node that was split');
  assert_equals(r.endContainer, f.a); assert_equals(r.endOffset, 2, 'a collapsed range grows to contain the node');
  var r2 = new Range(); r2.setStart(f.root, 1); r2.collapse(true);
  var frag = document.createDocumentFragment(); frag.append(el('p'), el('q'));
  r2.insertNode(frag);
  assert_equals(f.root.childNodes[1].localName, 'p'); assert_equals(f.root.childNodes[2].localName, 'q');
  assert_throws_dom('HierarchyRequestError', function() { var rc = new Range(); rc.setStart(document.createComment('c'), 0); rc.insertNode(el()); });
  var rt = new Range(); rt.setStart(document.createTextNode('t'), 0);
  assert_throws_dom('HierarchyRequestError', function() { rt.insertNode(el()); }, 'a text node without parent cannot be split');
}, 'insertNode');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 1); r.setEnd(f.abc, 4);
  var wrapper = el('w');
  r.surroundContents(wrapper);
  assert_equals(serKids(f.root), '<a>"a"<w>"bcd"</w>"ef"</a><b><c></c></b>"tail"');
  var bad = new Range(); bad.setStart(f.abc, 0); bad.setEnd(f.tail, 1);
  assert_throws_dom('InvalidStateError', function() { bad.surroundContents(el('x')); }, 'partially selected non-text node');
  assert_throws_dom('InvalidNodeTypeError', function() { new Range().surroundContents(document); });
  assert_throws_js(TypeError, function() { bad.surroundContents(); });
}, 'surroundContents');

test(function() {
  var f = fixture(), r = new Range();
  r.setStart(f.abc, 2); r.setEnd(f.tail, 2);
  assert_equals(r.toString(), 'cdefta');
  assert_equals(String(r), 'cdefta');
  r.selectNodeContents(f.root);
  assert_equals(r.toString(), 'abcdeftail');
  r.collapse();
  assert_equals(r.toString(), '');
  var r2 = new Range(); r2.setStart(f.abc, 1); r2.setEnd(f.abc, 3);
  assert_equals(r2.toString(), 'bc');
  var comment = document.createComment('c'); f.root.appendChild(comment);
  r.selectNodeContents(f.root);
  assert_equals(r.toString(), 'abcdeftail', 'only Text nodes contribute');
}, 'toString');

test(function() {
  // Range-mutations: splitText and normalize adjust boundary points
  var f = fixture();
  var r = new Range(); r.setStart(f.abc, 3); r.setEnd(f.abc, 5);
  f.abc.splitText(2);
  assert_equals(r.startContainer, f.abc.nextSibling); assert_equals(r.startOffset, 1);
  assert_equals(r.endContainer, f.abc.nextSibling); assert_equals(r.endOffset, 3);
  f.root.normalize();
  assert_equals(r.startContainer.data, 'abcdef'); assert_equals(r.startOffset, 3);
  var r2 = new Range(); r2.setStart(f.root, 0); r2.setEnd(f.root, 3);
  f.root.removeChild(f.b);
  assert_equals(r2.endOffset, 2);
  f.root.replaceChild(el('n'), f.a);
  assert_equals(r2.startOffset, 0);
}, 'Mutations adjust ranges');
