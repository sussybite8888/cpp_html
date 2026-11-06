// element.style and CSSStyleDeclaration (CSSOM section 6.6): the generated CSS property attributes, cssText,
// getPropertyValue/setProperty/removeProperty/getPropertyPriority, indexed access and [PutForwards=cssText].
// Hand-written after web-platform-tests css/cssom/CSSStyleDeclaration-*.html, cssom/cssstyledeclaration-*.html.
function div() { return document.createElement('div'); }

test(function() {
  var d = div();
  assert_true(d.style instanceof CSSStyleProperties);
  assert_true(d.style instanceof CSSStyleDeclaration);
  assert_equals(d.style, d.style, '[SameObject]');
  assert_equals(Object.prototype.toString.call(d.style), '[object CSSStyleProperties]');
  assert_equals(d.style.parentRule, null);
  assert_equals(d.style.length, 0);
  assert_equals(d.style.cssText, '');
}, 'element.style basics');

test(function() {
  var d = div();
  d.style.color = 'red';
  assert_equals(d.getAttribute('style'), 'color: red;');
  assert_equals(d.style.color, 'red');
  d.style.backgroundColor = '#ff0000';
  assert_equals(d.style.backgroundColor, 'rgb(255, 0, 0)');
  assert_equals(d.style['background-color'], 'rgb(255, 0, 0)');
  assert_equals(d.style.getPropertyValue('background-color'), 'rgb(255, 0, 0)');
  assert_equals(d.getAttribute('style'), 'color: red; background-color: rgb(255, 0, 0);');
  d.style['background-color'] = 'blue';
  assert_equals(d.style.backgroundColor, 'blue');
  d.style.color = '';
  assert_equals(d.style.color, '');
  assert_equals(d.getAttribute('style'), 'background-color: blue;');
  d.style.backgroundColor = '';
  assert_equals(d.getAttribute('style'), '', 'the style attribute stays, empty');
}, 'camelCase and dashed attributes round trip through the style attribute');

test(function() {
  var d = div();
  d.style.color = 'notacolor';
  assert_equals(d.style.color, '', 'invalid value is ignored');
  assert_false(d.hasAttribute('style'));
  d.style.color = 'red';
  d.style.color = 'notacolor';
  assert_equals(d.style.color, 'red', 'an invalid value leaves the old one');
  d.style.color = null;
  assert_equals(d.style.color, '', '[LegacyNullToEmptyString]: null removes');
  d.style.width = 'auto auto';
  assert_equals(d.style.width, '');
  d.style.opacity = 0.5;
  assert_equals(d.style.opacity, '0.5', 'numbers are stringified');
  d.style.opacity = { toString: function() { return '0.25'; } };
  assert_equals(d.style.opacity, '0.25');
  assert_throws_js(TypeError, function() { d.style.opacity = Symbol(); });
  assert_throws_exactly(7, function() { d.style.opacity = { toString: function() { throw 7; } }; });
}, 'attribute setter conversions');

test(function() {
  var d = div();
  d.style.webkitTransform = 'rotate(5deg)';
  assert_equals(d.style.transform, 'rotate(5deg)');
  assert_equals(d.style.WebkitTransform, 'rotate(5deg)');
  assert_equals(d.style['-webkit-transform'], 'rotate(5deg)');
  d.style.wordWrap = 'break-word';
  assert_equals(d.style.overflowWrap, 'break-word');
  assert_equals(d.style['word-wrap'], 'break-word');
  d.style.gridGap = '3px';
  assert_equals(d.style.gap, '3px');
  d.style.webkitBoxShadow = '1px 2px 3px red';
  assert_equals(d.style.boxShadow, 'red 1px 2px 3px');
  assert_equals(d.style.webkitBoxShadow, d.style.boxShadow);
}, 'webkit-cased and legacy alias attributes');

test(function() {
  var d = div();
  assert_equals(d.style.cssFloat, '');
  d.style.cssFloat = 'left';
  assert_equals(d.style.float, 'left');
  assert_equals(d.style.getPropertyValue('float'), 'left');
  assert_equals(d.getAttribute('style'), 'float: left;');
  d.style.float = 'right';
  assert_equals(d.style.cssFloat, 'right');
  var desc = Object.getOwnPropertyDescriptor(CSSStyleProperties.prototype, 'cssFloat');
  assert_equals(typeof desc.get, 'function'); assert_equals(typeof desc.set, 'function');
  assert_true(desc.enumerable); assert_true(desc.configurable);
}, 'cssFloat');

test(function() {
  var d = div();
  var names = ['color', 'backgroundColor', 'background-color', 'borderTopLeftRadius', 'border-top-left-radius',
               'marginInlineStart', 'webkitMaskImage', 'WebkitMaskImage', 'zIndex', 'font', 'fontFamily',
               'gridTemplateColumns', 'transitionDelay', 'textDecorationLine', 'aspectRatio', 'containerType'];
  names.forEach(function(n) {
    var desc;
    for (var o = d.style; o && !desc; o = Object.getPrototypeOf(o)) desc = Object.getOwnPropertyDescriptor(o, n);
    assert_true(!!desc, n + ' is an attribute');
    assert_true(n in d.style, n + ' in style');
    assert_equals(desc.enumerable, true); assert_equals(desc.configurable, true);
    assert_equals(typeof desc.get, 'function'); assert_equals(typeof desc.set, 'function');
  });
  assert_false('notAProperty' in d.style);
  assert_equals(d.style.notAProperty, undefined);
  d.style.notAProperty = 'x';
  assert_equals(d.style.notAProperty, 'x', 'an expando on the object');
  assert_equals(d.style.length, 0);
}, 'attributes exist for properties and expandos stay ordinary');

test(function() {
  var proto = CSSStyleProperties.prototype;
  var n = Object.getOwnPropertyNames(proto);
  assert_greater_than(n.length, 1000, 'camel, dashed and webkit forms of 600+ properties');
  assert_true(n.indexOf('cssFloat') >= 0);
  assert_true(n.indexOf('--custom') < 0, 'no custom property attributes');
  assert_true(n.indexOf('-webkit-text-fill-color') >= 0 || n.indexOf('webkitTextFillColor') >= 0);
}, 'the prototype carries the property attributes');

test(function() {
  var d = div();
  d.style.cssText = 'color: red; margin: 1px 2px !important';
  assert_equals(d.style.length, 5, 'margin expands to four longhands');
  assert_equals(d.style[0], 'color');
  assert_equals(d.style[1], 'margin-top');
  assert_equals(d.style.item(4), 'margin-left');
  assert_equals(d.style.item(5), '');
  assert_equals(d.style[5], undefined);
  assert_equals(d.style.getPropertyPriority('margin'), 'important');
  assert_equals(d.style.getPropertyPriority('margin-top'), 'important');
  assert_equals(d.style.getPropertyPriority('color'), '');
  assert_equals(d.style.margin, '1px 2px');
  assert_equals(d.style.cssText, 'color: red; margin: 1px 2px !important;');
  assert_array_equals(Object.keys(d.style).slice(0, 5), ['0', '1', '2', '3', '4']);
  d.style.cssText = '';
  assert_equals(d.style.length, 0);
  d.style.cssText = 'color: green;;;  width : 5px';
  assert_equals(d.getAttribute('style'), 'color: green; width: 5px;');
  d.style.cssText = 'garbage ; color: blue ; width: ;';
  assert_equals(d.style.cssText, 'color: blue;');
}, 'cssText, length, item and the indexed getter');

test(function() {
  var d = div();
  d.style.setProperty('margin-top', '3px');
  d.style.setProperty('padding', '1px', 'important');
  assert_equals(d.style.getPropertyValue('margin-top'), '3px');
  assert_equals(d.style.getPropertyPriority('padding-left'), 'important');
  d.style.setProperty('padding', '2px', 'IMPORTANT');
  assert_equals(d.style.getPropertyPriority('padding'), 'important', 'priority is case-insensitive');
  d.style.setProperty('padding', '3px', 'bogus');
  assert_equals(d.style.padding, '2px', 'an invalid priority makes setProperty do nothing');
  d.style.setProperty('padding', '3px', '');
  assert_equals(d.style.padding, '3px');
  assert_equals(d.style.getPropertyPriority('padding'), '');
  d.style.setProperty('COLOR', 'red');
  assert_equals(d.style.getPropertyValue('Color'), 'red', 'property names are ASCII case-insensitive');
  d.style.setProperty('margin-top', '');
  assert_equals(d.style.getPropertyValue('margin-top'), '', 'an empty value removes the property');
  d.style.setProperty('margin-top', null);
  d.style.setProperty('width', 'nope');
  assert_equals(d.style.width, '');
  d.style.setProperty('unknown-prop', '1');
  assert_equals(d.style.getPropertyValue('unknown-prop'), '');
  assert_equals(d.style.setProperty('height', '4px'), undefined);
  assert_throws_js(TypeError, function() { d.style.setProperty(); }, 'not enough arguments');
  assert_throws_js(TypeError, function() { d.style.setProperty('width'); });
  assert_throws_js(TypeError, function() { d.style.getPropertyValue(); });
  assert_equals(d.style.getPropertyValue(undefined), '', 'undefined is the string "undefined"');
}, 'setProperty, getPropertyValue, getPropertyPriority');

test(function() {
  var d = div();
  d.style.cssText = 'color: red; margin: 1px; --foo: bar';
  assert_equals(d.style.removeProperty('color'), 'red');
  assert_equals(d.style.removeProperty('color'), '', 'removing a missing property returns ""');
  assert_equals(d.style.removeProperty('margin'), '', 'Blink returns no value when removing a shorthand');
  assert_equals(d.style.length, 1);
  assert_equals(d.style.removeProperty('--foo'), 'bar');
  assert_equals(d.style.removeProperty('--FOO'), '', 'custom property names are case-sensitive');
  assert_equals(d.style.length, 0);
  assert_throws_js(TypeError, function() { d.style.removeProperty(); });
}, 'removeProperty');

test(function() {
  var d = div();
  d.style.setProperty('--My-Prop', ' 10px  ');
  assert_equals(d.style.getPropertyValue('--My-Prop'), '10px');
  assert_equals(d.style.getPropertyValue('--my-prop'), '');
  assert_equals(d.style.length, 1);
  assert_equals(d.style[0], '--My-Prop');
  d.style.setProperty('--x', 'url(foo) calc(1px + 2px)', 'important');
  assert_equals(d.style.getPropertyPriority('--x'), 'important');
  d.style.setProperty('--empty', '');
  assert_equals(d.style.getPropertyValue('--empty'), '', 'an empty value removes even a custom property');
  d.style.cssText = '--a:  b  c ; --d:{e}';
  assert_equals(d.style.getPropertyValue('--a'), 'b  c');
  assert_equals(d.style.getPropertyValue('--d'), '{e}');
}, 'custom properties');

test(function() {
  var d = div();
  d.style = 'color: red';
  assert_equals(d.style.color, 'red', '[PutForwards=cssText]');
  assert_equals(d.getAttribute('style'), 'color: red;');
  var s = d.style;
  d.style = 'width: 1px';
  assert_equals(d.style, s, 'the object is not replaced');
  assert_equals(s.cssText, 'width: 1px;');
  d.style.cssText = null;
  assert_equals(d.style.cssText, '', 'cssText is a plain DOMString: null is "null", which parses to nothing');
  assert_throws_js(TypeError, function() { d.style = Symbol(); });
}, 'PutForwards');

test(function() {
  var d = div();
  d.setAttribute('style', 'color: red; width: 3px');
  assert_equals(d.style.color, 'red');
  assert_equals(d.style.length, 2);
  var s = d.style;
  d.setAttribute('style', 'height: 1px');
  assert_equals(s.length, 1);
  assert_equals(s.height, '1px');
  assert_equals(s.color, '');
  d.removeAttribute('style');
  assert_equals(s.length, 0);
  s.color = 'blue';
  assert_equals(d.getAttribute('style'), 'color: blue;');
  d.style.cssText = 'color: red;';
  assert_equals(d.getAttribute('style'), 'color: red;');
}, 'the style attribute and the declaration stay in sync');

test(function() {
  var d = div();
  var calls = [];
  var mo = new MutationObserver(function(r) { calls.push(r); });
  mo.observe(d, {attributes: true, attributeOldValue: true});
  d.style.color = 'red';
  d.style.color = 'blue';
  var r = mo.takeRecords();
  assert_equals(r.length, 2);
  assert_equals(r[0].attributeName, 'style');
  assert_equals(r[0].oldValue, null);
  assert_equals(r[1].oldValue, 'color: red;');
}, 'writes through the declaration are attribute mutations');

test(function() {
  var proto = CSSStyleDeclaration.prototype;
  var cssText = Object.getOwnPropertyDescriptor(proto, 'cssText');
  var length = Object.getOwnPropertyDescriptor(proto, 'length');
  assert_throws_js(TypeError, function() { cssText.get.call({}); }, 'Illegal invocation');
  assert_throws_js(TypeError, function() { length.get.call(div()); });
  assert_throws_js(TypeError, function() { proto.getPropertyValue.call(null, 'color'); });
  var color = Object.getOwnPropertyDescriptor(CSSStyleProperties.prototype, 'color');
  assert_throws_js(TypeError, function() { color.get.call({}); });
  assert_throws_js(TypeError, function() { color.set.call(document, 'red'); });
  assert_throws_js(TypeError, function() { color.get.call(CSSStyleProperties.prototype); });
}, 'brand checks');

test(function() {
  var s = document.createElement('p').style;
  s.cssText = 'color: red !important';
  s.color = 'blue';
  assert_equals(s.color, 'blue', 'CSSOM setProperty without priority replaces an important declaration');
  assert_equals(s.getPropertyPriority('color'), '');
}, 'writes replace important declarations');

test(function() {
  var s = div().style;
  s.margin = '1px 2px 3px 4px';
  s.marginTop = '9px';
  assert_equals(s.margin, '9px 2px 3px 4px');
  s.margin = 'inherit';
  assert_equals(s.marginTop, 'inherit');
  assert_equals(s.cssText, 'margin: inherit;');
  s.background = 'url(a.png) no-repeat red';
  assert_equals(s.backgroundColor, 'red');
  assert_equals(s.backgroundRepeat, 'no-repeat');
  s.backgroundColor = 'blue';
  assert_equals(s.background.indexOf('blue') >= 0, true);
  s.font = '12px/1.5 serif';
  assert_equals(s.fontSize, '12px'); assert_equals(s.lineHeight, '1.5'); assert_equals(s.fontFamily, 'serif');
  s.all = 'initial';
  assert_equals(s.getPropertyValue('all'), 'initial');
}, 'shorthands expand and serialize');

test(function() {
  var c = document.createElement('div');
  c.innerHTML = '<p style="color: red; width: 5px">x</p><p style=""></p><p></p>';
  var p = c.firstChild;
  assert_equals(p.style.color, 'red', 'a parser-set style attribute is visible through element.style');
  assert_equals(p.style.length, 2);
  p.style.width = '6px';
  assert_equals(c.innerHTML.indexOf('style="color: red; width: 6px;"') >= 0, true, c.innerHTML);
  assert_equals(c.children[1].style.length, 0);
  assert_equals(c.children[2].style.cssText, '');
  assert_false(c.children[2].hasAttribute('style'), 'reading style does not create the attribute');
  c.children[2].style.color = 'red';
  assert_equals(c.children[2].getAttribute('style'), 'color: red;');
  var clone = p.cloneNode(true);
  assert_equals(clone.style.color, 'red');
  clone.style.color = 'blue';
  assert_equals(p.style.color, 'red', 'clones do not share the declaration');
  assert_true(clone.style !== p.style);
}, 'markup, serialization and cloning');

test(function() {
  assert_true(document.documentElement.style instanceof CSSStyleProperties);
  assert_true(document.body.style instanceof CSSStyleProperties);
  var a = document.createElement('a'), t = document.createElement('table'), b = document.createElement('button');
  [a, t, b].forEach(function(e) { e.style.color = 'red'; assert_equals(e.style.color, 'red'); });
  var unknown = document.createElement('foo-bar');
  unknown.style.color = 'red';
  assert_equals(unknown.style.color, 'red');
  assert_equals(document.createElementNS('http://www.w3.org/1999/xhtml', 'span').style.length, 0);
  assert_equals(document.createElementNS('urn:x', 'span').style, undefined, 'only HTMLElement has style here');
}, 'style on assorted elements');

promise_test(function(t) {
  return new Promise(function(resolve, reject) {
    var link = document.createElement('link');
    link.rel = 'stylesheet';
    link.href = 'data:text/css,.linked%20%7B%20color%3A%20red%20%7D';
    link.onload = function() { resolve(link); };
    link.onerror = function() { reject(new Error('link error')); };
    document.head.appendChild(link);
    t.add_cleanup(function() { link.remove(); });
  }).then(function(link) {
    var sheet = link.sheet;
    assert_true(sheet instanceof CSSStyleSheet);
    assert_equals(sheet.ownerNode, link);
    assert_equals(sheet.href, link.href);
    assert_equals(Array.prototype.indexOf.call(document.styleSheets, sheet) >= 0, true);
    // A data: URL is an opaque origin: the rules of the sheet are not script-readable (CSSOM section 6.1 origin-clean).
    assert_throws_dom('SecurityError', function() { sheet.cssRules; });
    assert_throws_dom('SecurityError', function() { sheet.rules; });
    assert_throws_dom('SecurityError', function() { sheet.insertRule('a{}', 0); });
  });
}, 'LinkStyle.sheet of a loaded <link>');
