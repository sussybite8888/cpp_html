// Hostile and degenerate input to the CSSOM bindings: nothing may crash or hang, errors are ordinary exceptions,
// objects outlive their owners, and re-entrant conversions cannot corrupt the lists. Sizes are small on purpose
// (unbounded growth is a bug to report, not something to measure at scale).
function mk(text) { var s = new CSSStyleSheet(); if (text) s.replaceSync(text); return s; }

test(function() {
  var s = mk('a { color: red }');
  var big = new Array(20001).join('x');
  s.insertRule(big + ' { color: red }', 0);
  assert_equals(s.cssRules.length, 2);
  s.cssRules[0].selectorText = big + big;
  s.cssRules[0].style.cssText = 'color:' + big;
  s.cssRules[0].style.setProperty('--x', big);
  assert_equals(s.cssRules[0].style.getPropertyValue('--x').length, big.length);
  s.replaceSync(new Array(5001).join('a{b:c}'));
  assert_equals(s.cssRules.length, 5000);
}, 'long strings');

test(function() {
  var s = mk('');
  for (var i = 0; i < 3000; i++) s.insertRule('.c' + i + ' { color: red }', s.cssRules.length);
  assert_equals(s.cssRules.length, 3000);
  for (var i = 0; i < 3000; i++) s.deleteRule(0);
  assert_equals(s.cssRules.length, 0);
}, 'many insertRule / deleteRule');

test(function() {
  var depth = 300, open = '', close = '';
  for (var i = 0; i < depth; i++) { open += '@media all {'; close += '}'; }
  var s = mk(open + 'a { }' + close);
  var r = s.cssRules[0], n = 0;
  while (r && r.cssRules && r.cssRules.length && n < 1000) { r = r.cssRules[0]; n++; }
  assert_less_than(n, 1000);
  var nest = '', nclose = '';
  for (var i = 0; i < 300; i++) { nest += '.a{'; nclose += '}'; }
  mk(nest + 'color:red' + nclose);
  assert_equals(mk(nest + nclose).cssRules.length >= 0, true);
  var t = mk(''); t.insertRule(open + 'a { }' + close, 0);   // nesting beyond the parser's cap is cut, not fatal
  assert_equals(t.cssRules.length, 1);
}, 'deeply nested rules');

test(function() {
  var st = document.createElement('div').style;
  assert_equals(st[''], undefined);
  assert_equals(st[-1], undefined);
  assert_equals(st[4294967295], undefined);
  assert_equals(st[4294967294], undefined);
  st.color = 'red';
  st[0] = 'width';
  assert_equals(st[0], 'color', 'indexed properties are read-only');
  assert_throws_js(TypeError, function() { 'use strict'; st[0] = 'width'; });
  assert_throws_js(TypeError, function() { 'use strict'; delete st[0]; });
  assert_false(Reflect.defineProperty(st, '0', {value: 'x'}));
  assert_false(Reflect.deleteProperty(st, '0'));
  assert_true(Object.getOwnPropertyNames(st).indexOf('0') >= 0);
  var d = Object.getOwnPropertyDescriptor(st, '0');
  assert_equals(d.value, 'color'); assert_true(d.enumerable); assert_false(d.writable);
  assert_equals(st.cssText, 'color: red;');
  st.setProperty('color', 'a\0b');
  st.setProperty('c\0olor', 'red');
  st.setProperty('color', '\ud800');
  st.setProperty('color', 'url(' + new Array(5000).join('a') + ')');
  assert_equals(st.cssText, 'color: red;');
}, 'indexed and odd property access on a declaration');

test(function() {
  var inputs = ['color: red', 'color: red; /* open', 'color: "open', 'color: url(open', 'color: ;;;', '}}}{{{', ':', 'a:b;c',
                '﻿color:red', 'color:red\\', '--x: {', '--x: (', 'a{b:c}', '@media', '!important', 'color: red !', 'x: y !important !important',
                'width: calc(', 'width: calc(1px +', 'background: url(', 'font: 12px/', '\0', '\\0 ', new Array(300).join('(')];
  var d = document.createElement('div');
  inputs.forEach(function(t) {
    d.style.cssText = t;
    d.setAttribute('style', t);
    var x = d.style.cssText + d.style.length;
    mk(t).cssRules.length;
    mk('a {' + t + '}').cssRules.length;
    try { mk('').insertRule(t, 0); } catch (e) { assert_true(e instanceof DOMException, t); }
  });
}, 'malformed declaration and rule text never crashes');

test(function() {
  var s = mk('a { color: red }');
  var order = [];
  var evil = {toString: function() { order.push('convert'); s.deleteRule(0); s.insertRule('z {}', 0); return 'b { }'; }};
  s.insertRule(evil, 0);
  assert_equals(s.cssRules.length, 2);
  var evilIndex = {valueOf: function() { s.replaceSync('q { }'); return 0; }};
  s.insertRule('r { }', evilIndex);
  assert_equals(s.cssRules[0].selectorText, 'r');
  var st = document.createElement('div').style;
  st.setProperty('color', {toString: function() { st.cssText = ''; return 'red'; }});
  assert_equals(st.color, 'red');
  st.cssText = {toString: function() { st.removeProperty('color'); return 'width: 1px'; }};
  assert_equals(st.cssText, 'width: 1px;');
}, 're-entrant argument conversion');

test(function() {
  var s = mk('a { color: red } @media print { b { width: 1px } } @keyframes k { from { top: 0 } }');
  var rule = s.cssRules[0], media = s.cssRules[1], kf = s.cssRules[2];
  var style = rule.style, inner = media.cssRules[0], frame = kf[0];
  s.deleteRule(0); s.deleteRule(0); s.deleteRule(0);
  style.color = 'blue';
  assert_equals(rule.style.color, 'blue');
  assert_equals(rule.parentStyleSheet, null);
  rule.selectorText = 'x';
  assert_equals(rule.cssText, 'x { color: blue; }');
  assert_equals(media.cssRules.length, 1);
  assert_equals(inner.parentRule, media);
  assert_equals(inner.parentStyleSheet, null);
  media.insertRule('c { }', 0);
  frame.keyText = '20%';
  kf.appendRule('90% { top: 1px }');
  media.media.appendMedium('screen');
  assert_equals(media.conditionText, 'print, screen');
  s = null; rule = null; media = null;
  assert_equals(style.cssText, 'color: blue;');
}, 'rules outlive their sheet');

test(function() {
  var el = document.createElement('style');
  el.textContent = 'a { color: red }';
  document.head.appendChild(el);
  var sheet = el.sheet, rule = sheet.cssRules[0], media = sheet.media, list = sheet.cssRules;
  el.remove();
  el = null;
  sheet.insertRule('b {}', 0);
  media.appendMedium('print');
  assert_equals(list.length, 2);
  rule.style.color = 'blue';
  assert_equals(sheet.ownerNode, null);
}, 'objects of a removed style element keep working');

test(function() {
  var junk = [];
  for (var i = 0; i < 3000; i++) {
    var s = mk('a' + i + ' { color: red; & b { color: blue } } @media print { c { } }');
    junk.push(s.cssRules[0].style, s.cssRules[1].cssRules, s.media);
    if (junk.length > 30) junk.length = 0;
    var e = document.createElement('div');
    e.style.color = 'red';
    e.style.cssText = 'width: ' + i + 'px';
  }
  assert_true(true);
}, 'churn: many short-lived sheets and styles');

test(function() {
  var l = document.styleSheets;
  assert_equals(l[1e9], undefined);
  assert_equals(l.item(1e9), null);
  assert_equals(l.item(-1), null, '-1 converts to 4294967295');
  assert_equals(l.item(NaN), l.item(0));
  assert_equals(l.item('0'), l.item(0));
  assert_throws_js(TypeError, function() { l.item(); });
  assert_throws_js(TypeError, function() { l.item(Symbol()); });
  assert_equals(l.length, l.length);
  l.length = 5;
  assert_true(l.length !== 5);
  var r = mk('a{}').cssRules;
  assert_equals(r.item(99), null);
  assert_equals(r[99], undefined);
  assert_equals(Object.keys(r).join(), '0');
  assert_false(Reflect.set(r, '0', 1) && r[0] === 1);
}, 'list index edge cases');

test(function() {
  var many = [];
  for (var i = 0; i < 1500; i++) many.push(new CSSStyleSheet());
  document.adoptedStyleSheets = many;
  assert_equals(document.adoptedStyleSheets.length, 1500);
  document.adoptedStyleSheets = [many[0], many[0], many[0]];
  assert_equals(document.adoptedStyleSheets.length, 3, 'duplicates are allowed');
  document.adoptedStyleSheets = new Set([many[1], many[2]]);
  assert_equals(document.adoptedStyleSheets.length, 2, 'any iterable');
  document.adoptedStyleSheets = (function*() { yield many[3]; })();
  assert_equals(document.adoptedStyleSheets.length, 1);
  assert_throws_exactly(5, function() { document.adoptedStyleSheets = (function*() { yield many[3]; throw 5; })(); });
  assert_equals(document.adoptedStyleSheets.length, 1, 'a failed assignment leaves the old list');
  var evil = {};
  evil[Symbol.iterator] = function() { return {next: function() { document.adoptedStyleSheets = []; return {done: true}; }}; };
  document.adoptedStyleSheets = evil;
  assert_equals(document.adoptedStyleSheets.length, 0);
  document.adoptedStyleSheets = [];
  var p = document.adoptedStyleSheets;
  assert_true(Array.isArray(p));
  assert_true(Object.isExtensible(p));
  p.foo = 1;
  assert_equals(p.foo, 1, 'non-index properties are ordinary');
  assert_equals(p.length, 0);
  assert_throws_js(RangeError, function() { p.length = -1; });
  assert_throws_js(TypeError, function() { 'use strict'; p.length = 5; }, 'length cannot grow');
  assert_throws_js(TypeError, function() { 'use strict'; p[3] = many[0]; }, 'no holes');
  assert_throws_js(TypeError, function() { p.push(many[0]); p.push(many[1]); p.splice(0, 1, 1); });
  document.adoptedStyleSheets = [];
}, 'adoptedStyleSheets conversions and re-entrancy');

test(function() {
  var s = mk('');
  for (var i = 0; i < 40; i++) {
    try { new CSSStyleSheet({media: new Array(100).join('(')}); } catch (e) {}
    s.media.mediaText = new Array(2000).join('a,');
    s.media.mediaText = ')))(((';
    s.media.appendMedium('a'.repeat(1000));
  }
  assert_true(s.media.length >= 0);
}, 'hostile media queries');

test(function() {
  var p = new Proxy({}, {get: function() { throw new Error('trap'); }});
  assert_throws_js(Error, function() { new CSSStyleSheet(p); });
  assert_throws_js(TypeError, function() { new CSSStyleSheet({media: Symbol()}); });
  assert_throws_js(TypeError, function() { new CSSStyleSheet({baseURL: Symbol()}); });
  assert_throws_dom('NotAllowedError', function() { new CSSStyleSheet({baseURL: 'http://a b/'}); });
  var sub = Reflect.construct(CSSStyleSheet, [], Object);
  assert_equals(Object.getPrototypeOf(sub), Object.prototype, 'NewTarget decides the prototype');
  assert_throws_js(TypeError, function() { StyleSheet.prototype.type; });
}, 'constructor edge cases');

test(function() {
  var d = document.createElement('div');
  var names = Object.getOwnPropertyNames(CSSStyleProperties.prototype);
  names.forEach(function(n) {
    var desc = Object.getOwnPropertyDescriptor(CSSStyleProperties.prototype, n);
    if (!desc.get) return;
    desc.get.call(d.style);
  });
  names.slice(0, 700).forEach(function(n) {
    var desc = Object.getOwnPropertyDescriptor(CSSStyleProperties.prototype, n);
    if (desc.set) desc.set.call(d.style, 'inherit');
  });
  assert_greater_than(d.style.length, 100);
  d.style.cssText = '';
  assert_equals(d.style.length, 0);
}, 'every property attribute can be read and written');
