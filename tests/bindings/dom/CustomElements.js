// Hand-ported from web-platform-tests/wpt custom-elements/CustomElementRegistry.html, custom-elements/custom-element-registry/define.html (name and constructor checks), custom-elements/HTMLElement-constructor.html, custom-elements/upgrading/Node-cloneNode.html, custom-elements/custom-element-registry/upgrade.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

var XHTML = 'http://www.w3.org/1999/xhtml';
function ctor() { return function CE() {}; }

test(function() {
  var r = new CustomElementRegistry();
  assert_true(r instanceof CustomElementRegistry);
  assert_equals(r.get('x-foo'), undefined);
  assert_equals(r.getName(function() {}), null);
  assert_throws_js(TypeError, function() { r.define('x-a', 5); });
  assert_throws_js(TypeError, function() { r.define('x-a', {}); });
  assert_throws_js(TypeError, function() { r.define('x-a', function() {}.bind()); void 0; r.define('x-a', () => {}); }, 'arrow functions are not constructors');
  assert_throws_js(TypeError, function() { r.define('x-a'); });
  assert_throws_js(TypeError, function() { r.get(); });
  assert_throws_js(TypeError, function() { r.getName(5); });
}, 'CustomElementRegistry argument checks');

test(function() {
  var r = new CustomElementRegistry();
  ['', 'a', 'A-b', 'a-B', '1-a', 'a b-c', 'annotation-xml', 'color-profile', 'font-face', 'font-face-src', 'font-face-uri',
   'font-face-format', 'font-face-name', 'missing-glyph'].forEach(function(name) {
    assert_throws_dom('SyntaxError', function() { r.define(name, ctor()); }, JSON.stringify(name));
  });
  ['x-a', 'a-b', 'a-1', 'a--', 'a-é', 'x-a.b', 'a-😀', 'my-element'].forEach(function(name) {
    r.define(name, ctor());
    assert_true(r.get(name) !== undefined, name);
  });
}, 'Valid and invalid custom element names');

test(function() {
  var r = new CustomElementRegistry();
  var C = ctor();
  r.define('x-one', C);
  assert_equals(r.get('x-one'), C);
  assert_equals(r.getName(C), 'x-one');
  assert_throws_dom('NotSupportedError', function() { r.define('x-one', ctor()); }, 'name already used');
  assert_throws_dom('NotSupportedError', function() { r.define('x-two', C); }, 'constructor already used');
  assert_equals(r.get('x-two'), undefined);
  assert_equals(r.get('X-ONE'), undefined);
  var other = new CustomElementRegistry();
  other.define('x-one', C);
  assert_equals(other.getName(C), 'x-one', 'registries are independent');
}, 'define, get and getName');

test(function() {
  var order = [];
  var proto = {
    get connectedCallback() { order.push('connectedCallback'); return function() {}; },
    get disconnectedCallback() { order.push('disconnectedCallback'); return function() {}; },
    get adoptedCallback() { order.push('adoptedCallback'); return function() {}; },
    get attributeChangedCallback() { order.push('attributeChangedCallback'); return function() {}; }
  };
  var target = function() {};
  target.prototype = proto;
  target.observedAttributes = ['a', 'b'];
  var C = new Proxy(target, {get: function(t, k, r) { if (typeof k === 'string') order.push(k); return Reflect.get(t, k, r); }});
  new CustomElementRegistry().define('x-order', C);
  var firstKeys = order.slice(0, 6);
  assert_array_equals(firstKeys, ['prototype', 'connectedCallback', 'disconnectedCallback', 'adoptedCallback',
                                  'attributeChangedCallback', 'observedAttributes']);
  assert_true(order.indexOf('disabledFeatures') > order.indexOf('observedAttributes'));
  assert_throws_js(TypeError, function() {
    var D = function() {}; D.prototype = 5;
    new CustomElementRegistry().define('x-bad', D);
  }, 'prototype must be an object');
  assert_throws_js(Error, function() {
    var E = function() {}; Object.defineProperty(E.prototype, 'connectedCallback', {get: function() { throw new Error('cb'); }});
    new CustomElementRegistry().define('x-throws', E);
  });
}, 'define reads prototype, lifecycle callbacks and observedAttributes in order');

test(function() {
  var r = new CustomElementRegistry();
  var C = ctor(); C.prototype.connectedCallback = 5;
  assert_throws_js(TypeError, function() { r.define('x-nonfn', C); }, 'a callback that is not callable');
  var D = ctor(); D.prototype.attributeChangedCallback = function() {}; D.observedAttributes = 5;
  assert_throws_js(TypeError, function() { r.define('x-attrs', D); });
}, 'define converts callbacks and observedAttributes');

async_test(function(t) {
  var r = new CustomElementRegistry();
  var p = r.whenDefined('x-later');
  assert_true(p instanceof Promise);
  assert_equals(r.whenDefined('x-later'), p, 'the same promise for the same name');
  var C = ctor();
  p.then(t.step_func_done(function(v) { assert_equals(v, C); }));
  r.define('x-later', C);
}, 'whenDefined resolves with the constructor');

promise_test(function(t) {
  var r = new CustomElementRegistry();
  r.define('x-now', ctor());
  return r.whenDefined('x-now').then(function(c) { assert_equals(c, r.get('x-now')); });
}, 'whenDefined for an already defined name resolves');

promise_test(function(t) {
  return new CustomElementRegistry().whenDefined('bad name').then(function() { assert_unreached('should reject'); }, function(e) {
    assert_equals(e.name, 'SyntaxError');
  });
}, 'whenDefined rejects invalid names with SyntaxError (no throw)');

// Upgrading and lifecycle callbacks need the window's registry (HTMLElement's [HTMLConstructor] looks the definition up
// through the document, and `window.customElements` is null until browser-core installs a CustomElementRegistry per Window).
test_skip_until('browser-core', function() {
  var r = new CustomElementRegistry();
  var log = [];
  class MyEl extends HTMLElement {
    constructor() { super(); log.push('ctor'); }
    connectedCallback() { log.push('connected'); }
    static get observedAttributes() { return ['a']; }
    attributeChangedCallback(n, o, v) { log.push(['attr', n, o, v]); }
  }
  r.define('my-el', MyEl);
  var e = new MyEl();
  assert_true(e instanceof HTMLElement);
  assert_equals(e.localName, 'my-el');
  e.setAttribute('a', '1');
  assert_equals(log[1][0], 'attr');
}, 'Autonomous custom element construction and attributeChangedCallback');
