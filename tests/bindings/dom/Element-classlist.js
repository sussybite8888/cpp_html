// Hand-ported from web-platform-tests/wpt dom/nodes/Element-classlist.html, dom/lists/DOMTokenList-*.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var e = el();
  var list = e.classList;
  assert_true(list instanceof DOMTokenList);
  assert_equals(e.classList, list, 'SameObject');
  assert_equals(list.length, 0);
  assert_equals(list.value, '');
  assert_equals(String(list), '');
  assert_equals(list[0], undefined);
  assert_equals(list.item(0), null);
}, 'classList of an element without class');

test(function() {
  var e = el();
  e.setAttribute('class', '  a b\tc\n a ');
  var list = e.classList;
  assert_equals(list.length, 3, 'duplicates are removed from the token set');
  assert_equals(list[0], 'a'); assert_equals(list[1], 'b'); assert_equals(list[2], 'c');
  assert_equals(list.value, '  a b\tc\n a ', 'value is the raw attribute');
  assert_true(list.contains('b'));
  assert_false(list.contains('B'));
  assert_false(list.contains(''));
}, 'DOMTokenList parses the class attribute');

test(function() {
  var e = el(); var list = e.classList;
  list.add('x');
  assert_equals(e.getAttribute('class'), 'x');
  list.add('y', 'z', 'x');
  assert_equals(e.getAttribute('class'), 'x y z');
  list.remove('y', 'nope');
  assert_equals(e.getAttribute('class'), 'x z');
  list.remove('x', 'z');
  assert_equals(e.getAttribute('class'), '', 'removing all leaves an empty attribute');
  assert_true(e.hasAttribute('class'));
  list.add();
  list.remove();
}, 'add and remove serialize the ordered set');

test(function() {
  var list = el().classList;
  assert_throws_dom('SyntaxError', function() { list.add(''); });
  assert_throws_dom('SyntaxError', function() { list.remove(''); });
  assert_throws_dom('InvalidCharacterError', function() { list.add('a b'); });
  assert_throws_dom('InvalidCharacterError', function() { list.toggle('a\tb'); });
  assert_throws_dom('SyntaxError', function() { list.toggle(''); });
  assert_throws_dom('SyntaxError', function() { list.replace('', 'x'); });
  assert_throws_dom('InvalidCharacterError', function() { list.replace('x', 'a b'); });
  assert_throws_dom('InvalidCharacterError', function() { list.add('fine', 'bad token'); });
  assert_false(list.contains('fine'), 'the whole call fails before mutating');
}, 'token validation errors');

test(function() {
  var e = el(); var list = e.classList;
  assert_true(list.toggle('a'));
  assert_false(list.toggle('a'));
  assert_true(list.toggle('a', true));
  assert_true(list.toggle('a', true));
  assert_false(list.toggle('a', false));
  assert_false(list.toggle('a', false));
  assert_equals(e.getAttribute('class'), '');
}, 'toggle');

test(function() {
  var e = el(); e.className = 'a b c'; var list = e.classList;
  assert_true(list.replace('b', 'x'));
  assert_equals(e.className, 'a x c');
  assert_false(list.replace('nope', 'y'));
  assert_true(list.replace('a', 'c'));
  assert_equals(e.className, 'c x', 'replacing with an existing token drops the duplicate');
  assert_true(list.replace('x', 'x'));
}, 'replace');

test(function() {
  var e = el(); e.className = 'a b';
  var list = e.classList;
  list.value = 'q r s';
  assert_equals(e.className, 'q r s');
  assert_equals(list.length, 3);
  e.className = 'z';
  assert_equals(list.length, 1, 'the list is live');
  assert_equals(list[0], 'z');
  e.removeAttribute('class');
  assert_equals(list.length, 0);
}, 'DOMTokenList is live');

test(function() {
  var list = el().classList;
  assert_throws_js(TypeError, function() { list.supports('x'); }, 'no supported tokens for classList');
  var e = el(); e.className = 'a b c';
  assert_array_equals(Array.from(e.classList), ['a', 'b', 'c']);
  assert_array_equals(Array.from(e.classList.keys()), [0, 1, 2]);
  assert_array_equals(Array.from(e.classList.values()), ['a', 'b', 'c']);
  assert_array_equals(Array.from(e.classList.entries()).map(function(p) { return p.join(':'); }), ['0:a', '1:b', '2:c']);
  var seen = [];
  e.classList.forEach(function(v, i, l) { seen.push(v + i + (l === e.classList)); });
  assert_array_equals(seen, ['a0true', 'b1true', 'c2true']);
  assert_equals(DOMTokenList.prototype[Symbol.iterator], DOMTokenList.prototype.values);
}, 'DOMTokenList iteration and supports');

test(function() {
  var e = el(); e.className = 'a b';
  var list = e.classList;
  assert_equals(Object.getOwnPropertyNames(list).join(), '0,1');
  list[5] = 'x';
  assert_equals(list[5], undefined, 'indexed properties are read-only');
  assert_equals(list.length, 2);
  assert_equals(Object.getOwnPropertyDescriptor(list, '0').writable, false);
}, 'DOMTokenList indexed properties');
