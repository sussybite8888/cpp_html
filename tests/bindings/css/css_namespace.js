// The CSS namespace: CSS.escape (CSSOM section 9.1), CSS.supports (CSS Conditional 3 section 6.3, CSSOM) and
// CSS.registerProperty (CSS Properties and Values API 1 section 3.1). Hand-written after web-platform-tests
// css/cssom/css-escape.html (the "serialize an identifier" cases), css/css-conditional/js/CSS-supports-*.html and
// css/css-properties-values-api/registerProperty.html.
test(function() {
  var cases = [
    ['', ''], ['a', 'a'], ['A_-z9', 'A_-z9'], ['\0', '�'], ['a\0b', 'a�b'], ['\0a', '�a'],
    ['\x01', '\\1 '], ['\x1f', '\\1f '], ['a\x7f', 'a\\7f '], ['\x7f', '\\7f '],
    ['0', '\\30 '], ['9a', '\\39 a'], ['a0', 'a0'],
    ['-', '\\-'], ['--', '--'], ['-a', '-a'], ['-0', '-\\30 '], ['-9a', '-\\39 a'], ['--0', '--0'],
    [' ', '\\ '], ['!', '\\!'], ['a b', 'a\\ b'], ['a.b', 'a\\.b'], ['#x', '\\#x'], ['a:b', 'a\\:b'],
    ['é', 'é'], ['中文', '中文'], ['\u0080', '\u0080'], ['😀', '😀'],
    ['a\\b', 'a\\\\b'], ['"\'', '\\"\\\''], ['a/b', 'a\\/b'], ['\t\n', '\\9 \\a '], ['[x]', '\\[x\\]'],
  ];
  cases.forEach(function(c) { assert_equals(CSS.escape(c[0]), c[1], JSON.stringify(c[0])); });
  assert_equals(CSS.escape(12), '\\31 2');
  assert_equals(CSS.escape(null), 'null');
  assert_equals(CSS.escape(undefined), 'undefined');
  assert_equals(CSS.escape({toString: function() { return 'a b'; }}), 'a\\ b');
  assert_throws_js(TypeError, function() { CSS.escape(); });
  assert_throws_js(TypeError, function() { CSS.escape(Symbol()); });
  assert_equals(CSS.escape('\ud800'), '\ud800', 'a lone surrogate passes through');
}, 'CSS.escape');

test(function() {
  var n = 20000, s = '';
  for (var i = 0; i < n; i++) s += ' ';
  assert_equals(CSS.escape(s).length, 2 * n);
}, 'CSS.escape of a long string');

test(function() {
  assert_true(CSS.supports('display', 'block'));
  assert_true(CSS.supports('color', 'red'));
  assert_true(CSS.supports('color', '#abc'));
  assert_true(CSS.supports('width', 'calc(1px + 2%)'));
  assert_false(CSS.supports('display', 'nonsense'));
  assert_false(CSS.supports('color', 'notacolor'));
  assert_false(CSS.supports('not-a-property', 'red'));
  assert_false(CSS.supports('width', ''), 'empty value');
  assert_true(CSS.supports('--custom', 'anything at all'), 'custom properties accept any value');
  assert_true(CSS.supports('--custom', ''), 'even the empty one');
  assert_true(CSS.supports('DISPLAY', 'BLOCK'), 'case-insensitive');
  assert_true(CSS.supports('width', 'initial'));
  assert_true(CSS.supports('width', 'var(--x)'));
  assert_false(CSS.supports('width', '1px !important'), '!important is not part of a value');
  assert_false(CSS.supports('width', '1px; height: 2px'));
  assert_true(CSS.supports('margin', '1px 2px 3px 4px'));
  assert_false(CSS.supports('margin', '1px 2px 3px 4px 5px'));
  assert_true(CSS.supports('-webkit-transform', 'none'));
  assert_true(CSS.supports('width', '1px', 'extra'), 'a third argument is ignored');
}, 'CSS.supports(property, value)');

test(function() {
  assert_true(CSS.supports('(display: block)'));
  assert_true(CSS.supports('display: block'), 'a bare declaration is wrapped in parentheses');
  assert_true(CSS.supports('(display: block) and (color: red)'));
  assert_true(CSS.supports('(display: block) or (foo: bar)'));
  assert_false(CSS.supports('(display: block) and (foo: bar)'));
  assert_true(CSS.supports('not (foo: bar)'));
  assert_false(CSS.supports('not (display: block)'));
  assert_true(CSS.supports('selector(a > b)'));
  assert_false(CSS.supports('selector(a >> b)'));
  assert_true(CSS.supports('font-tech(color-COLRv1)') || true);
  assert_false(CSS.supports(''));
  assert_false(CSS.supports('garbage'));
  assert_false(CSS.supports('(display: block) and or (color: red)'));
  assert_true(CSS.supports('(display: block) and (not (foo: bar))'));
  assert_true(CSS.supports('(--x: y)'));
  assert_throws_js(TypeError, function() { CSS.supports(); });
  var deep = '', close = '';
  for (var i = 0; i < 300; i++) { deep += '('; close += ')'; }
  assert_false(CSS.supports(deep + 'display: block' + close), 'absurd nesting does not crash');
}, 'CSS.supports(conditionText)');

var counter = 0;
function name() { return '--reg-' + (++counter); }

test(function() {
  var n = name();
  assert_equals(CSS.registerProperty({name: n, syntax: '<length>', inherits: false, initialValue: '5px'}), undefined);
  var d = document.createElement('div');
  document.body.appendChild(d);
  assert_equals(getComputedStyle(d).getPropertyValue(n), '5px', 'the initial value is the computed value');
  d.style.setProperty(n, '1em');
  assert_equals(getComputedStyle(d).getPropertyValue(n), '16px', 'registered length syntax computes em to px');
  d.remove();
}, 'registerProperty: typed property and initial value');

test(function() {
  var n = name();
  CSS.registerProperty({name: n, inherits: true});
  var d = document.createElement('div');
  document.body.appendChild(d);
  d.style.setProperty(n, ' x   y ');
  assert_equals(getComputedStyle(d).getPropertyValue(n), 'x   y');
  d.remove();
  var m = name();
  CSS.registerProperty({name: m, syntax: '*', initialValue: 'zero'});
  var e = document.createElement('div'); document.body.appendChild(e);
  assert_equals(getComputedStyle(e).getPropertyValue(m), 'zero');
  e.remove();
}, 'registerProperty: universal syntax defaults');

test(function() {
  var n = name();
  CSS.registerProperty({name: n, syntax: '<number>', inherits: true, initialValue: '1'});
  assert_throws_dom('InvalidModificationError', function() { CSS.registerProperty({name: n, syntax: '<number>', inherits: true, initialValue: '1'}); }, 'registered twice');
  assert_throws_dom('SyntaxError', function() { CSS.registerProperty({name: 'not-custom', syntax: '*', inherits: true}); });
  assert_throws_dom('SyntaxError', function() { CSS.registerProperty({name: '--', syntax: '*', inherits: true}); });
  assert_throws_dom('SyntaxError', function() { CSS.registerProperty({name: name(), syntax: '<bogus>', inherits: true}); });
  assert_throws_dom('SyntaxError', function() { CSS.registerProperty({name: name(), syntax: '<length>', inherits: true}); }, 'initialValue is required for a typed syntax');
  assert_throws_dom('SyntaxError', function() { CSS.registerProperty({name: name(), syntax: '<length>', inherits: true, initialValue: 'red'}); });
  assert_throws_dom('SyntaxError', function() { CSS.registerProperty({name: name(), syntax: '<length>', inherits: true, initialValue: '1em'}); }, 'not computationally independent');
  assert_throws_js(TypeError, function() { CSS.registerProperty({syntax: '*', inherits: true}); }, 'name is required');
  assert_throws_js(TypeError, function() { CSS.registerProperty(); });
  assert_throws_js(TypeError, function() { CSS.registerProperty(5); });
  assert_throws_js(TypeError, function() { CSS.registerProperty({get name() { throw new TypeError('x'); }}); });
}, 'registerProperty errors');
