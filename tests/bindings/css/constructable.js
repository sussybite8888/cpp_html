// Constructable stylesheets and adoptedStyleSheets (CSSOM section 6.1.2, 6.2.1; Constructable Stylesheets).
// Hand-written after web-platform-tests css/cssom/CSSStyleSheet-constructable.html and
// css/css-cascade/constructable-*.html.
test(function() {
  var s = new CSSStyleSheet();
  assert_equals(s.cssRules.length, 0);
  assert_equals(s.ownerNode, null);
  assert_equals(s.ownerRule, null);
  assert_equals(s.parentStyleSheet, null);
  assert_equals(s.href, null);
  assert_equals(s.title, null);
  assert_equals(s.disabled, false);
  assert_equals(s.media.mediaText, '');
  assert_equals(s.type, 'text/css');
}, 'new CSSStyleSheet() defaults');

test(function() {
  var s = new CSSStyleSheet({media: 'print, screen', disabled: true, baseURL: 'http://example.com/dir/'});
  assert_equals(s.media.mediaText, 'print, screen');
  assert_equals(s.disabled, true);
  var m = new CSSStyleSheet({media: s.media});
  assert_equals(m.media.mediaText, 'print, screen', 'a MediaList argument');
  assert_equals(new CSSStyleSheet(undefined).media.mediaText, '');
  assert_equals(new CSSStyleSheet(null).media.mediaText, '');
  assert_equals(new CSSStyleSheet({}).disabled, false);
  assert_equals(new CSSStyleSheet({disabled: 1}).disabled, true);
  assert_throws_js(TypeError, function() { new CSSStyleSheet(5); });
  assert_throws_js(TypeError, function() { new CSSStyleSheet('x'); });
}, 'CSSStyleSheetInit');

test(function() {
  var order = [];
  new CSSStyleSheet({
    get media() { order.push('media'); return ''; },
    get disabled() { order.push('disabled'); return false; },
    get baseURL() { order.push('baseURL'); return null; },
  });
  assert_array_equals(order, ['baseURL', 'disabled', 'media'], 'dictionary members in lexicographic order');
  assert_throws_exactly(3, function() { new CSSStyleSheet({get media() { throw 3; }}); });
}, 'CSSStyleSheetInit member order');

test(function() {
  assert_throws_dom('NotAllowedError', function() { new CSSStyleSheet({baseURL: 'http://[bad'}); });
  assert_equals(new CSSStyleSheet({baseURL: 'http://example.com/rel/path/'}).constructor, CSSStyleSheet);
}, 'an invalid baseURL throws NotAllowedError');

test(function() {
  class Sub extends CSSStyleSheet { hello() { return 1; } }
  var s = new Sub();
  assert_true(s instanceof Sub);
  assert_true(s instanceof CSSStyleSheet);
  assert_equals(s.hello(), 1);
  assert_equals(Object.getPrototypeOf(s), Sub.prototype);
}, 'subclassing');

test(function() {
  var s = new CSSStyleSheet();
  s.replaceSync('a { color: red } b { }');
  assert_equals(s.cssRules.length, 2);
  s.replaceSync('c { }');
  assert_equals(s.cssRules.length, 1);
  assert_equals(s.cssRules[0].selectorText, 'c');
  s.replaceSync('@import url(x.css); d { }');
  assert_equals(s.cssRules.length, 1, '@import is ignored in replaceSync');
  assert_equals(s.cssRules[0].selectorText, 'd');
  s.replaceSync('');
  assert_equals(s.cssRules.length, 0);
  assert_throws_js(TypeError, function() { s.replaceSync(); });
  var plain = document.createElement('style');
  document.head.appendChild(plain);
  assert_throws_dom('NotAllowedError', function() { plain.sheet.replaceSync('a{}'); });
  plain.remove();
}, 'replaceSync');

promise_test(function() {
  var s = new CSSStyleSheet();
  var p = s.replace('a { color: red }');
  assert_true(p instanceof Promise);
  return p.then(function(r) {
    assert_equals(r, s, 'resolves with the sheet');
    assert_equals(s.cssRules.length, 1);
  });
}, 'replace resolves with the sheet');

promise_test(function() {
  var plain = document.createElement('style');
  document.head.appendChild(plain);
  var sheet = plain.sheet;
  plain.remove();
  return promise_rejects_dom(null, 'NotAllowedError', sheet.replace('a{}')).then(function() {
    return promise_rejects_js(null, TypeError, new CSSStyleSheet().replace(Symbol()));
  });
}, 'replace never throws: it rejects');

test(function() {
  var s = new CSSStyleSheet();
  assert_throws_dom('SyntaxError', function() { s.insertRule('@import url(x.css)', 0); }, '@import cannot be inserted');
}, 'constructed sheets reject @import rules');

test(function() {
  document.adoptedStyleSheets = [];
  assert_equals(document.adoptedStyleSheets.length, 0);
  var a = new CSSStyleSheet(), b = new CSSStyleSheet();
  document.adoptedStyleSheets = [a, b];
  var list = document.adoptedStyleSheets;
  assert_true(Array.isArray(list));
  assert_equals(list.length, 2);
  assert_equals(list[0], a);
  assert_equals(list[1], b);
  assert_equals(document.adoptedStyleSheets, list, 'the same ObservableArray each time');
  document.adoptedStyleSheets = [b];
  assert_equals(list.length, 1, 'the live array follows the setter');
  assert_equals(list[0], b);
  document.adoptedStyleSheets = [];
  assert_equals(list.length, 0);
}, 'adoptedStyleSheets setter and identity');

test(function() {
  var a = new CSSStyleSheet(), b = new CSSStyleSheet(), c = new CSSStyleSheet();
  var l = document.adoptedStyleSheets;
  l.push(a);
  l.push(b, c);
  assert_equals(document.adoptedStyleSheets.length, 3);
  assert_equals(l.pop(), c);
  assert_equals(document.adoptedStyleSheets.length, 2);
  l.unshift(c);
  assert_array_equals(l, [c, a, b]);
  l.splice(1, 1);
  assert_array_equals(l, [c, b]);
  l.reverse();
  assert_array_equals(l, [b, c]);
  l[0] = a;
  assert_array_equals(l, [a, c]);
  l.length = 1;
  assert_array_equals(l, [a]);
  assert_equals(l.shift(), a);
  assert_equals(l.length, 0);
  assert_equals(document.adoptedStyleSheets.length, 0);
  l.push(a);
  delete l[0];
  assert_equals(l.length, 0, 'delete removes the element and the array keeps no hole');
}, 'array mutation methods write through (ObservableArray)');

test(function() {
  var l = document.adoptedStyleSheets;
  assert_throws_js(TypeError, function() { l.push({}); }, 'not a sheet');
  assert_throws_js(TypeError, function() { l.push(null); });
  assert_throws_js(TypeError, function() { l[0] = 'x'; });
  assert_throws_js(TypeError, function() { document.adoptedStyleSheets = [1]; });
  assert_throws_js(TypeError, function() { document.adoptedStyleSheets = 5; });
  assert_throws_js(TypeError, function() { document.adoptedStyleSheets = null; });
  assert_equals(l.length, 0, 'a failed write changes nothing');
  var s = document.createElement('style');
  document.head.appendChild(s);
  assert_throws_dom('NotAllowedError', function() { l.push(s.sheet); }, 'a non-constructed sheet');
  assert_throws_dom('NotAllowedError', function() { document.adoptedStyleSheets = [s.sheet]; });
  s.remove();
  assert_equals(l.length, 0);
}, 'invalid adopted sheets');

test(function() {
  var iframe = document.createElement('iframe');
  document.body.appendChild(iframe);
  var other = iframe.contentWindow;
  var foreign = new other.CSSStyleSheet();
  assert_throws_dom('NotAllowedError', function() { document.adoptedStyleSheets = [foreign]; },
                    'a sheet constructed in another document');
  var mine = new CSSStyleSheet();
  try {
    other.document.adoptedStyleSheets = [mine];
    assert_unreached('expected NotAllowedError');
  } catch (e) {   // a DOMException of the iframe's realm
    assert_equals(e.name, 'NotAllowedError');
    assert_true(e instanceof other.DOMException);
  }
  iframe.remove();
}, 'sheets are tied to their constructor document');

test(function() {
  var s = new CSSStyleSheet();
  s.replaceSync('.adopted-target { margin-left: 7px }');
  var el = document.createElement('div');
  el.className = 'adopted-target';
  document.body.appendChild(el);
  assert_equals(getComputedStyle(el).marginLeft, '0px');
  document.adoptedStyleSheets = [s];
  assert_equals(getComputedStyle(el).marginLeft, '7px', 'adopted sheets apply');
  s.disabled = true;
  assert_equals(getComputedStyle(el).marginLeft, '0px');
  s.disabled = false;
  s.insertRule('.adopted-target { margin-left: 9px }', s.cssRules.length);
  assert_equals(getComputedStyle(el).marginLeft, '9px', 'later rules win and mutations apply');
  s.replaceSync('.adopted-target { margin-left: 3px }');
  assert_equals(getComputedStyle(el).marginLeft, '3px');
  document.adoptedStyleSheets = [];
  assert_equals(getComputedStyle(el).marginLeft, '0px');
  el.remove();
}, 'adopted style sheets take part in the cascade');

test(function() {
  var host = document.createElement('div');
  document.body.appendChild(host);
  var root = host.attachShadow({mode: 'open'});
  var inner = document.createElement('p');
  root.appendChild(inner);
  var s = new CSSStyleSheet();
  s.replaceSync('p { padding-top: 11px }');
  assert_equals(root.adoptedStyleSheets.length, 0);
  root.adoptedStyleSheets = [s];
  assert_equals(root.adoptedStyleSheets[0], s);
  assert_equals(getComputedStyle(inner).paddingTop, '11px');
  assert_equals(document.adoptedStyleSheets.length, 0, 'per tree scope');
  assert_true(root.adoptedStyleSheets !== document.adoptedStyleSheets);
  var s2 = new CSSStyleSheet();
  document.adoptedStyleSheets = [s2];
  root.adoptedStyleSheets.push(s2);
  assert_equals(root.adoptedStyleSheets.length, 2, 'one sheet can be adopted by several scopes of its document');
  document.adoptedStyleSheets = [];
  host.remove();
}, 'shadowRoot.adoptedStyleSheets');

test(function() {
  var d = Object.getOwnPropertyDescriptor(Document.prototype, 'adoptedStyleSheets');
  assert_throws_js(TypeError, function() { d.get.call({}); });
  assert_throws_js(TypeError, function() { d.set.call(document.createElement('div'), []); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(Document.prototype, 'styleSheets').get.call(null); });
}, 'brand checks');
