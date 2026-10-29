// Hand-ported from web-platform-tests/wpt dom/traversal/TreeWalker-basic.html, TreeWalker-currentNode.html, TreeWalker-traversal-*.html, NodeIterator.html, NodeFilter-constants.html, TreeWalker-acceptNode-filter.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function fixture() {
  // <root> <a> "t1" <b/> </a> <!--c--> <d> <e/> </d> "t2" </root>
  var root = el('root'), a = el('a'), b = el('b'), d = el('d'), e = el('e');
  var t1 = document.createTextNode('t1'), t2 = document.createTextNode('t2'), c = document.createComment('c');
  a.append(t1, b); d.append(e); root.append(a, c, d, t2);
  return {root: root, a: a, b: b, d: d, e: e, t1: t1, t2: t2, c: c};
}
function walk(tw) { var out = []; for (var n = tw.nextNode(); n; n = tw.nextNode()) out.push(n.nodeName); return out.join(' '); }

test(function() {
  assert_equals(NodeFilter.FILTER_ACCEPT, 1); assert_equals(NodeFilter.FILTER_REJECT, 2); assert_equals(NodeFilter.FILTER_SKIP, 3);
  assert_equals(NodeFilter.SHOW_ALL, 0xFFFFFFFF); assert_equals(NodeFilter.SHOW_ELEMENT, 1); assert_equals(NodeFilter.SHOW_ATTRIBUTE, 2);
  assert_equals(NodeFilter.SHOW_TEXT, 4); assert_equals(NodeFilter.SHOW_CDATA_SECTION, 8);
  assert_equals(NodeFilter.SHOW_PROCESSING_INSTRUCTION, 64); assert_equals(NodeFilter.SHOW_COMMENT, 128);
  assert_equals(NodeFilter.SHOW_DOCUMENT, 256); assert_equals(NodeFilter.SHOW_DOCUMENT_TYPE, 512); assert_equals(NodeFilter.SHOW_DOCUMENT_FRAGMENT, 1024);
}, 'NodeFilter constants');

test(function() {
  var f = fixture();
  var tw = document.createTreeWalker(f.root);
  assert_true(tw instanceof TreeWalker);
  assert_equals(tw.root, f.root); assert_equals(tw.currentNode, f.root);
  assert_equals(tw.whatToShow, 0xFFFFFFFF); assert_equals(tw.filter, null);
  assert_equals(walk(tw), 'a #text b #comment d e #text');
  assert_equals(tw.currentNode, f.t2);
  assert_equals(tw.nextNode(), null);
  assert_equals(tw.currentNode, f.t2, 'a failed traversal leaves currentNode');
}, 'TreeWalker nextNode walks in document order');

test(function() {
  var f = fixture();
  var tw = document.createTreeWalker(f.root, NodeFilter.SHOW_ELEMENT);
  assert_equals(walk(tw), 'a b d e');
  assert_equals(tw.previousNode(), f.d);
  assert_equals(tw.parentNode(), f.root);
  assert_equals(tw.parentNode(), null, 'parentNode stops at the root');
  assert_equals(tw.firstChild(), f.a);
  assert_equals(tw.nextSibling(), f.d);
  assert_equals(tw.previousSibling(), f.a);
  assert_equals(tw.lastChild(), f.b);
  assert_equals(tw.previousSibling(), null);
  tw.currentNode = f.root;
  assert_equals(tw.lastChild(), f.d);
  tw.currentNode = f.e;
  assert_equals(tw.parentNode(), f.d);
}, 'TreeWalker structural navigation with whatToShow');

test(function() {
  var f = fixture();
  var tw = document.createTreeWalker(f.root, NodeFilter.SHOW_ALL, {acceptNode: function(n) {
    return n === f.a ? NodeFilter.FILTER_REJECT : n === f.d ? NodeFilter.FILTER_SKIP : NodeFilter.FILTER_ACCEPT;
  }});
  assert_equals(walk(tw), '#comment e #text', 'REJECT skips the subtree, SKIP only the node');
  var fn = document.createTreeWalker(f.root, NodeFilter.SHOW_ELEMENT, function(n) { return n.localName === 'b' ? 1 : 3; });
  assert_equals(walk(fn), 'b');
  assert_equals(typeof fn.filter, 'function');
  var bad = document.createTreeWalker(f.root, NodeFilter.SHOW_ELEMENT, function() { throw new Error('filter'); });
  assert_throws_js(Error, function() { bad.nextNode(); });
  var unk = document.createTreeWalker(f.root, NodeFilter.SHOW_ELEMENT, function() { return 42; });
  assert_equals(unk.nextNode(), null, 'unknown results other than ACCEPT skip');
}, 'TreeWalker filters');

test(function() {
  var f = fixture();
  var tw = document.createTreeWalker(f.root);
  tw.currentNode = f.e;
  assert_equals(tw.currentNode, f.e);
  assert_throws_js(TypeError, function() { tw.currentNode = null; });
  tw.currentNode = el('outside');
  assert_not_equals(tw.currentNode, f.e, 'currentNode may leave the root');
  assert_throws_js(TypeError, function() { document.createTreeWalker(); });
  assert_throws_js(TypeError, function() { document.createTreeWalker(null); });
  assert_equals(document.createTreeWalker(f.root, 4).whatToShow, 4);
  assert_equals(document.createTreeWalker(f.root, -1).whatToShow, 0xFFFFFFFF, 'unsigned long conversion');
}, 'TreeWalker currentNode and construction');

test(function() {
  var f = fixture();
  var it = document.createNodeIterator(f.root, NodeFilter.SHOW_ELEMENT | NodeFilter.SHOW_TEXT);
  assert_true(it instanceof NodeIterator);
  assert_equals(it.root, f.root); assert_equals(it.referenceNode, f.root); assert_true(it.pointerBeforeReferenceNode);
  var out = []; for (var n = it.nextNode(); n; n = it.nextNode()) out.push(n.nodeName);
  assert_equals(out.join(' '), 'root a #text b d e #text');
  assert_false(it.pointerBeforeReferenceNode);
  assert_equals(it.referenceNode, f.t2);
  var back = []; for (var m = it.previousNode(); m; m = it.previousNode()) back.push(m.nodeName);
  assert_equals(back.join(' '), '#text e d b #text a root');
  assert_true(it.pointerBeforeReferenceNode);
  it.detach();
  assert_equals(it.nextNode(), f.root, 'detach is a no-op');
}, 'NodeIterator');

test(function() {
  var f = fixture();
  var it = document.createNodeIterator(f.root, NodeFilter.SHOW_ELEMENT);
  it.nextNode(); it.nextNode(); it.nextNode();  // root, a, b
  assert_equals(it.referenceNode, f.b);
  f.a.removeChild(f.b);
  assert_equals(it.referenceNode, f.t1, 'removing the reference node moves it to the previous sibling (DOM section 6.1 NodeIterator pre-removing steps)');
  assert_false(it.pointerBeforeReferenceNode);
  assert_equals(it.nextNode(), f.d);
  f.root.removeChild(f.d);
  assert_equals(it.referenceNode, f.c, 'the previous sibling of the removed subtree');
  assert_equals(it.nextNode(), null);
}, 'NodeIterator reference node follows removals');
