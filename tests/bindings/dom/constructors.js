// Hand-ported from web-platform-tests/wpt dom/nodes/Document-constructor.html, DocumentFragment-constructor.html, Node-constructible.html, DOMImplementation-constructor at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var d = new Document();
  assert_true(d instanceof Document); assert_true(d instanceof Node);
  assert_equals(d.childNodes.length, 0);
  assert_equals(d.contentType, 'application/xml');
  assert_equals(d.characterSet, 'UTF-8');
  assert_equals(d.URL, document.URL);
  assert_equals(d.documentURI, document.URL);
  assert_equals(d.compatMode, 'CSS1Compat');
  assert_equals(d.doctype, null); assert_equals(d.documentElement, null);
  assert_not_equals(new Document(), d);
  assert_equals(d.createElement('Foo').localName, 'Foo');
  assert_throws_js(TypeError, function() { Document(); });
}, 'new Document()');

test(function() {
  var f = new DocumentFragment();
  assert_true(f instanceof DocumentFragment); assert_equals(f.nodeType, 11); assert_equals(f.ownerDocument, document);
  f.append(el()); assert_equals(f.childElementCount, 1);
  assert_throws_js(TypeError, function() { DocumentFragment(); });
}, 'new DocumentFragment()');

test(function() {
  assert_throws_js(TypeError, function() { new Node(); });
  assert_throws_js(TypeError, function() { new CharacterData(); });
  assert_throws_js(TypeError, function() { new Element(); });
  assert_throws_js(TypeError, function() { new DocumentType(); });
  assert_throws_js(TypeError, function() { new Attr(); });
  assert_throws_js(TypeError, function() { new NodeList(); });
  assert_throws_js(TypeError, function() { new HTMLCollection(); });
  assert_throws_js(TypeError, function() { new DOMImplementation(); });
  assert_throws_js(TypeError, function() { new DOMTokenList(); });
  assert_throws_js(TypeError, function() { new NamedNodeMap(); });
  assert_equals(Node.length, 0); assert_equals(Text.length, 0); assert_equals(Comment.length, 0);
  assert_equals(Document.length, 0); assert_equals(EventTarget.length, 0);
  assert_equals(Object.getOwnPropertyDescriptor(Node, 'name').value, 'Node');
}, 'Interfaces without constructors throw TypeError');

test(function() {
  var props = ['Node', 'Element', 'Document', 'DocumentFragment', 'Text', 'Comment', 'CDATASection', 'ProcessingInstruction',
               'CharacterData', 'Attr', 'DocumentType', 'ShadowRoot', 'Range', 'StaticRange', 'AbstractRange', 'Selection',
               'NodeIterator', 'TreeWalker', 'MutationObserver', 'MutationRecord', 'AbortController',
               'AbortSignal', 'Event', 'EventTarget', 'CustomEvent', 'DOMException', 'DOMPoint', 'DOMRect', 'DOMMatrix',
               'DOMQuad', 'XPathResult', 'XPathEvaluator', 'XPathExpression', 'MouseEvent', 'KeyboardEvent', 'UIEvent',
               'FocusEvent', 'InputEvent', 'WheelEvent', 'PointerEvent', 'CompositionEvent', 'CustomElementRegistry'];
  props.forEach(function(name) {
    var d = Object.getOwnPropertyDescriptor(self, name);
    assert_true(d !== undefined, name + ' is defined');
    assert_true(d.writable && d.configurable && !d.enumerable, name + ' is a normal interface object property');
    assert_equals(typeof d.value, 'function', name);
    assert_true(d.value.prototype !== undefined, name + ' has a prototype');
    assert_equals(d.value.prototype.constructor, d.value);
    assert_equals(d.value.prototype[Symbol.toStringTag], name, name + ' @@toStringTag');
  });
}, 'Interface objects are exposed on the global with the WebIDL property attributes');

test(function() {
  // [Unscopable] members of ParentNode / ChildNode / Slottable on Element (WebIDL section 3.7.3)
  var u = Element.prototype[Symbol.unscopables];
  assert_equals(Object.getPrototypeOf(u), null);
  ['before', 'after', 'replaceWith', 'remove', 'prepend', 'append', 'replaceChildren', 'slot'].forEach(function(n) {
    assert_true(u[n], n + ' is unscopable');
  });
  assert_equals(u.getAttribute, undefined);
  var d = Object.getOwnPropertyDescriptor(Element.prototype, Symbol.unscopables);
  assert_false(d.writable); assert_false(d.enumerable); assert_true(d.configurable);
  assert_equals(CharacterData.prototype[Symbol.unscopables].remove, true);
  assert_equals(DocumentType.prototype[Symbol.unscopables].after, true);
}, 'Symbol.unscopables on Element, CharacterData and DocumentType');
