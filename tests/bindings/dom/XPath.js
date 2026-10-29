// Hand-ported from web-platform-tests/wpt domxpath/evaluator-constructor.html, document.html, xpath-result-types.html, ordered-iterator, snapshot, resolver, createExpression.html, evaluate-namespace, functions at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

function doc() {
  var d = document.implementation.createDocument(null, null);
  var root = d.createElement('root');
  d.appendChild(root);
  var a1 = d.createElement('a'); a1.setAttribute('id', 'one'); a1.setAttribute('n', '1'); a1.append('first');
  var a2 = d.createElement('a'); a2.setAttribute('id', 'two'); a2.setAttribute('n', '2'); a2.append('second');
  var b = d.createElement('b'); b.append(d.createElement('c'));
  root.append(a1, d.createComment('cmt'), a2, b);
  return d;
}
function names(result) {
  var out = [], n;
  while ((n = result.iterateNext())) out.push(n.nodeName);
  return out;
}

test(function() {
  var ev = new XPathEvaluator();
  assert_true(ev instanceof XPathEvaluator);
  var d = doc();
  var expr = ev.createExpression('//a', d);
  assert_true(expr instanceof XPathExpression);
  var r = expr.evaluate(d, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null);
  assert_true(r instanceof XPathResult);
  assert_equals(r.resultType, XPathResult.ORDERED_NODE_ITERATOR_TYPE);
  assert_equals(names(r).join(), 'a,a');
  assert_equals(r.iterateNext(), null);
  assert_equals(typeof document.evaluate, 'function');
  assert_equals(typeof document.createExpression, 'function');
  assert_equals(typeof document.createNSResolver, 'function');
}, 'XPathEvaluator and document.evaluate surface');

test(function() {
  assert_equals(XPathResult.ANY_TYPE, 0); assert_equals(XPathResult.NUMBER_TYPE, 1); assert_equals(XPathResult.STRING_TYPE, 2);
  assert_equals(XPathResult.BOOLEAN_TYPE, 3); assert_equals(XPathResult.UNORDERED_NODE_ITERATOR_TYPE, 4);
  assert_equals(XPathResult.ORDERED_NODE_ITERATOR_TYPE, 5); assert_equals(XPathResult.UNORDERED_NODE_SNAPSHOT_TYPE, 6);
  assert_equals(XPathResult.ORDERED_NODE_SNAPSHOT_TYPE, 7); assert_equals(XPathResult.ANY_UNORDERED_NODE_TYPE, 8);
  assert_equals(XPathResult.FIRST_ORDERED_NODE_TYPE, 9);
}, 'XPathResult constants');

test(function() {
  var d = doc();
  var n = d.evaluate('count(//a)', d, null, XPathResult.NUMBER_TYPE, null);
  assert_equals(n.resultType, XPathResult.NUMBER_TYPE); assert_equals(n.numberValue, 2);
  var s = d.evaluate('string(//a[@id="two"])', d, null, XPathResult.STRING_TYPE, null);
  assert_equals(s.stringValue, 'second');
  var b = d.evaluate('//a[@n > 1]', d, null, XPathResult.BOOLEAN_TYPE, null);
  assert_true(b.booleanValue);
  assert_throws_js(TypeError, function() { return n.stringValue; });
  assert_throws_js(TypeError, function() { return s.numberValue; });
  assert_throws_js(TypeError, function() { return s.singleNodeValue; });
  var any = d.evaluate('1 + 2', d, null, XPathResult.ANY_TYPE, null);
  assert_equals(any.resultType, XPathResult.NUMBER_TYPE); assert_equals(any.numberValue, 3);
  assert_equals(d.evaluate('"x"', d, null, 0, null).resultType, XPathResult.STRING_TYPE);
  assert_equals(d.evaluate('true()', d, null, 0, null).resultType, XPathResult.BOOLEAN_TYPE);
  assert_equals(d.evaluate('//a', d, null, 0, null).resultType, XPathResult.UNORDERED_NODE_ITERATOR_TYPE);
}, 'XPath result types and conversions');

test(function() {
  var d = doc();
  var snap = d.evaluate('/root/*', d, null, XPathResult.ORDERED_NODE_SNAPSHOT_TYPE, null);
  assert_equals(snap.snapshotLength, 3);
  assert_equals(snap.snapshotItem(0).getAttribute('id'), 'one');
  assert_equals(snap.snapshotItem(2).nodeName, 'b');
  assert_equals(snap.snapshotItem(3), null);
  assert_throws_js(TypeError, function() { snap.iterateNext(); });
  var single = d.evaluate('//a', d, null, XPathResult.FIRST_ORDERED_NODE_TYPE, null);
  assert_equals(single.singleNodeValue.getAttribute('id'), 'one');
  assert_equals(d.evaluate('//zzz', d, null, XPathResult.ANY_UNORDERED_NODE_TYPE, null).singleNodeValue, null);
  var it = d.evaluate('//a', d, null, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null);
  assert_false(it.invalidIteratorState);
  d.documentElement.appendChild(d.createElement('late'));
  assert_true(it.invalidIteratorState, 'modifying the document invalidates iterators');
  assert_throws_dom('InvalidStateError', function() { it.iterateNext(); });
}, 'Snapshots, single nodes and iterator invalidation');

test(function() {
  var d = doc();
  assert_equals(names(d.evaluate('/root/a | /root/b', d, null, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null)).join(), 'a,a,b');
  assert_equals(names(d.evaluate('/root/*[position()=last()]', d, null, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null)).join(), 'b');
  assert_equals(names(d.evaluate('//c/ancestor::*', d, null, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null)).join(), 'root,b');
  assert_equals(names(d.evaluate('/root/comment()', d, null, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null)).join(), '#comment');
  assert_equals(names(d.evaluate('//a/text()', d, null, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null)).join(), '#text,#text');
  assert_equals(names(d.evaluate('//@id', d, null, XPathResult.ORDERED_NODE_ITERATOR_TYPE, null)).join(), 'id,id');
  assert_equals(d.evaluate('string-length("héllo")', d, null, 1, null).numberValue, 5);
  assert_equals(d.evaluate('concat("a", "b", 1)', d, null, 2, null).stringValue, 'ab1');
  assert_equals(d.evaluate('substring("12345", 2, 3)', d, null, 2, null).stringValue, '234');
  assert_equals(d.evaluate('normalize-space("  a  b ")', d, null, 2, null).stringValue, 'a b');
  assert_equals(d.evaluate('translate("abc", "abc", "ABC")', d, null, 2, null).stringValue, 'ABC');
  assert_true(d.evaluate('contains("hello", "ell") and starts-with("hello", "he")', d, null, 3, null).booleanValue);
  assert_equals(d.evaluate('sum(//a/@n)', d, null, 1, null).numberValue, 3);
  assert_equals(d.evaluate('floor(2.7) + ceiling(2.1) + round(2.5)', d, null, 1, null).numberValue, 8);
  assert_true(Number.isNaN(d.evaluate('number("x")', d, null, 1, null).numberValue));
  assert_equals(d.evaluate('7 mod 3 * 2 div 4', d, null, 1, null).numberValue, 0.5);
  assert_equals(d.evaluate('name(/root/comment())', d, null, 2, null).stringValue, '', 'comments have no name');
  assert_equals(d.evaluate('local-name(/root)', d, null, 2, null).stringValue, 'root');
}, 'XPath axes, node tests and functions');

test(function() {
  var d = document.implementation.createDocument(null, null);
  var root = d.createElementNS('urn:ns', 'p:root'); d.appendChild(root);
  root.appendChild(d.createElementNS('urn:ns', 'p:kid'));
  assert_equals(d.evaluate('count(//kid)', d, null, 1, null).numberValue, 0, 'unprefixed names are in no namespace');
  var resolver = function(prefix) { return prefix === 'x' ? 'urn:ns' : null; };
  assert_equals(d.evaluate('count(//x:kid)', d, resolver, 1, null).numberValue, 1);
  assert_equals(d.evaluate('count(//x:kid)', d, {lookupNamespaceURI: resolver}, 1, null).numberValue, 1);
  assert_equals(d.evaluate('count(//p:kid)', d, d.createNSResolver(root), 1, null).numberValue, 1);
  assert_throws_dom('NamespaceError', function() { d.evaluate('//q:kid', d, null, 1, null); });
  assert_throws_dom('SyntaxError', function() { d.evaluate('//', d, null, 1, null); });
  assert_throws_dom('SyntaxError', function() { d.evaluate('a[', d, null, 1, null); });
  assert_throws_dom('SyntaxError', function() { d.createExpression('1 +'); });
  assert_throws_dom('NotSupportedError', function() { d.evaluate('1', d, null, 99, null); });
  assert_throws_dom('SyntaxError', function() { d.evaluate('unknownfn()', d, null, 1, null); });
  assert_throws_js(TypeError, function() { d.evaluate(); });
}, 'XPath namespace resolvers and errors');
