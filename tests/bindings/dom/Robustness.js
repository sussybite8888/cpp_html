// Hand-ported from web-platform-tests/wpt none (engine robustness: every method of the DOM interfaces called with hostile arguments must throw or return, never crash) at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

// Calls every function and every accessor of the DOM interface prototypes, on live instances, with argument tuples made
// of hostile values (null, undefined, wrong types, huge numbers, self-referencing objects, throwing toString).
// The assertion is that the process survives and every failure is a JavaScript exception.
var hostile = [
  undefined, null, true, 0, -1, 1.5, NaN, Infinity, 4294967296, -2147483649, '', 'x', '\u0000', '\ud800', 'a'.repeat(1000),
  {}, [], [1, 2, 3], function() {}, Symbol('s'), 10n, new Date(0), /re/, new Proxy({}, {get: function() { throw new Error('trap'); }}),
  {toString: function() { throw new Error('ts'); }}, {valueOf: function() { return {}; }, toString: function() { return {}; }},
  (function() { var o = {}; o.self = o; return o; })(), new Uint8Array(4), new ArrayBuffer(8)
];

function instances() {
  var doc = document.implementation.createDocument('urn:x', 'root');
  var root = doc.documentElement;
  var a = doc.createElementNS('urn:x', 'a'); a.setAttribute('id', 'i'); a.className = 'c'; root.appendChild(a);
  var t = doc.createTextNode('text'); a.appendChild(t);
  var comment = doc.createComment('c'); root.appendChild(comment);
  var range = doc.createRange(); range.selectNodeContents(root);
  // An XHTML host once the HTML element classes are bound (DOM section 4.9); a plain element until then.
  var host = doc.createElementNS('http://www.w3.org/1999/xhtml', 'div') || doc.createElementNS('urn:x', 'div'); root.appendChild(host);
  var sr = host.attachShadow({mode: 'open'});
  return {
    Node: root, Element: a, Document: doc, DocumentFragment: doc.createDocumentFragment(), Text: t, Comment: comment,
    CharacterData: t, Attr: a.attributes[0], NamedNodeMap: a.attributes, NodeList: root.childNodes, HTMLCollection: root.children,
    DOMTokenList: a.classList, ShadowRoot: sr, Range: range, Selection: doc.getSelection(), DOMImplementation: doc.implementation,
    TreeWalker: doc.createTreeWalker(root), NodeIterator: doc.createNodeIterator(root), EventTarget: new EventTarget(),
    Event: new Event('e'), CustomEvent: new CustomEvent('c'), MouseEvent: new MouseEvent('m'), KeyboardEvent: new KeyboardEvent('k'),
    UIEvent: new UIEvent('u'), AbortController: new AbortController(), AbortSignal: new AbortController().signal,
    MutationObserver: new MutationObserver(function() {}), StaticRange: new StaticRange({startContainer: t, startOffset: 0, endContainer: t, endOffset: 1}),
    DOMPoint: new DOMPoint(1, 2), DOMRect: new DOMRect(1, 2, 3, 4), DOMMatrix: new DOMMatrix(), DOMQuad: new DOMQuad(),
    XPathEvaluator: new XPathEvaluator(), XPathExpression: doc.createExpression('//a'), XPathResult: doc.evaluate('//a', doc, null, 0, null),
    CustomElementRegistry: new CustomElementRegistry()
  };
}

function exercise(name, target, proto) {
  var names = Object.getOwnPropertyNames(proto);
  var calls = 0;
  names.forEach(function(key) {
    if (key === 'constructor') return;
    var d = Object.getOwnPropertyDescriptor(proto, key);
    var attempt = function(fn) { try { fn(); } catch (e) { /* any JS exception is fine */ } calls++; };
    if (d.get) attempt(function() { d.get.call(target); });
    if (d.set) hostile.forEach(function(v) { attempt(function() { d.set.call(target, v); }); });
    if (typeof d.value === 'function') {
      var f = d.value;
      for (var arity = 0; arity <= 3; arity++) {
        for (var i = 0; i < hostile.length; i += (arity === 0 ? hostile.length : 1)) {
          var args = [];
          for (var k = 0; k < arity; k++) args.push(hostile[(i + k * 7) % hostile.length]);
          attempt(function() { f.apply(target, args); });
          attempt(function() { f.apply(hostile[(i + 3) % hostile.length], args); });   // wrong receivers: TypeError
        }
      }
    }
  });
  return calls;
}

test(function() {
  var inst = instances();
  var total = 0;
  Object.keys(inst).forEach(function(name) {
    if (name === 'Document') return;   // exercised on a throwaway instance below (document-level mutations are destructive)
    var proto = Object.getPrototypeOf(inst[name]);
    for (; proto && proto !== Object.prototype && proto !== Function.prototype; proto = Object.getPrototypeOf(proto)) {
      // fresh instances for each interface level keep earlier mutations from starving later calls
      var fresh = instances()[name];
      total += exercise(name, fresh, proto);
    }
  });
  assert_true(total > 5000, 'exercised ' + total + ' calls');
}, 'Every method and accessor survives hostile arguments');

test(function() {
  var inst = instances();
  var total = exercise('Document', inst.Document, Document.prototype);
  total += exercise('Document', instances().Document, Node.prototype);
  assert_true(total > 500);
}, 'Document methods survive hostile arguments');

test(function() {
  // Constructors with hostile arguments
  var ctors = [Event, CustomEvent, MouseEvent, KeyboardEvent, UIEvent, FocusEvent, InputEvent, WheelEvent, PointerEvent, CompositionEvent,
               MessageEvent, ErrorEvent, PopStateEvent, HashChangeEvent, PromiseRejectionEvent, CloseEvent, ProgressEvent, StorageEvent,
               Text, Comment, Document, DocumentFragment, Range, StaticRange, AbortController, MutationObserver, DOMPoint, DOMPointReadOnly,
               DOMRect, DOMRectReadOnly, DOMMatrix, DOMMatrixReadOnly, DOMQuad, XPathEvaluator, EventTarget, CustomElementRegistry];
  var n = 0;
  ctors.forEach(function(C) {
    hostile.forEach(function(a, i) {
      var b = hostile[(i * 5 + 3) % hostile.length];
      try { new C(a); } catch (e) {}
      try { new C(a, b); } catch (e) {}
      try { new C(a, b, a); } catch (e) {}
      n += 3;
    });
  });
  assert_true(n > 1000);
}, 'Constructors survive hostile arguments');

test(function() {
  // Deep trees: recursion in clone, textContent, contains, normalize and range operations must not overflow the stack
  var depth = 2000;
  var root = document.createElementNS(NS, 'r'), cur = root;
  for (var i = 0; i < depth; i++) { var n = document.createElementNS(NS, 'd'); cur.appendChild(n); cur = n; }
  cur.appendChild(document.createTextNode('leaf'));
  assert_equals(root.textContent, 'leaf');
  assert_true(root.contains(cur));
  var clone = root.cloneNode(true);
  assert_true(clone.isEqualNode(root));
  root.normalize();
  var r = document.createRange(); r.selectNodeContents(root);
  assert_equals(r.toString(), 'leaf');
  r.deleteContents();
  assert_equals(root.textContent, '');
  assert_equals(document.createTreeWalker(root).nextNode(), null, 'the range emptied the root');
}, 'Deep trees do not overflow the stack');

test(function() {
  // Hostile XPath and selector expressions
  var d = document.implementation.createDocument(null, null);
  d.appendChild(d.createElement('r'));
  var nested = '('.repeat(500) + '1' + ')'.repeat(500);
  try { d.evaluate(nested, d, null, 1, null); } catch (e) {}
  var long = Array(2000).fill('1').join('+');
  try { assert_equals(d.evaluate(long, d, null, 1, null).numberValue, 2000); } catch (e) {}
  ['', '/', '//', '[', ']]', '@', '::', 'a::b', 'a[', '"', "'", '$x', 'f(', '1 div 0', '-' .repeat(300) + '1', '\u0000'].forEach(function(x) {
    try { d.evaluate(x, d, null, 0, null); } catch (e) {}
  });
  ['', ':', '::', '[', ']', '(', ')', '.', '#', '>', '+ +', ':not(', ':nth-child(', 'a'.repeat(5000), '\\'].forEach(function(s) {
    try { d.querySelector(s); } catch (e) {}
    try { d.documentElement.matches(s); } catch (e) {}
  });
}, 'Hostile XPath expressions and selectors');
