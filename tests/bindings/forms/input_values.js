// HTMLInputElement value modes, value sanitization per type, the type attribute change rules (HTML §4.10.5.1-§4.10.5.4).
function input(type, attrs) {
  var i = document.createElement('input');
  if (type !== undefined) i.setAttribute('type', type);
  for (var k in (attrs || {})) i.setAttribute(k, attrs[k]);
  return i;
}
function sanitized(type, attrs, raw) { var i = input(type, attrs); i.value = raw; return i.value; }

test(function() {
  var types = ['hidden','text','search','tel','url','email','password','date','month','week','time','datetime-local','number','range','color',
               'checkbox','radio','file','submit','image','reset','button'];
  types.forEach(function(t) { var i = input(t); assert_equals(i.type, t, t); });
  assert_equals(input().type, 'text');
  assert_equals(input('TEXT').type, 'text');
  assert_equals(input('Date').type, 'date');
  assert_equals(input('bogus').type, 'text');
  assert_equals(input('').type, 'text');
  var i = input('range'); i.type = 'number'; assert_equals(i.getAttribute('type'), 'number');
}, 'the type attribute is an enumerated attribute with 22 states');

test(function() {
  ['text', 'search', 'tel', 'password'].forEach(function(t) {
    assert_equals(sanitized(t, {}, 'a\nb\r\nc\rd'), 'abcd', t + ' strips newlines');
    assert_equals(sanitized(t, {}, '  a b  '), '  a b  ', t + ' keeps whitespace');
  });
  assert_equals(sanitized('url', {}, ' \n http://x.test/ \t'), 'http://x.test/', 'url strips newlines and trims');
  assert_equals(sanitized('email', {}, ' a@b.test \n'), 'a@b.test');
  assert_equals(sanitized('email', {multiple: ''}, ' a@b.test ,\n c@d.test '), 'a@b.test,c@d.test');
  assert_equals(sanitized('email', {multiple: ''}, ' , a@b.test'), ',a@b.test');
}, 'text-like value sanitization');

test(function() {
  var cases = [['1', '1'], ['-1.5', '-1.5'], ['.5', '.5'], ['1e3', '1e3'], ['1E-3', '1E-3'], ['', ''], ['abc', ''], ['1.', ''], ['+1', ''],
               [' 1', ''], ['1 ', ''], ['--1', ''], ['0x10', ''], ['1e', ''], ['Infinity', ''], ['1e999', ''], ['-', ''], ['.', '']];
  cases.forEach(function(c) { assert_equals(sanitized('number', {}, c[0]), c[1], 'number ' + JSON.stringify(c[0])); });
}, 'number value sanitization');

test(function() {
  assert_equals(input('range').value, '50', 'default value is the midpoint');
  assert_equals(input('range', {min: '10', max: '20'}).value, '15');
  assert_equals(input('range', {min: '0', max: '1', step: '1'}).value, '1', 'ties go to the larger step');
  assert_equals(input('range', {min: '30', max: '10'}).value, '30', 'max below min acts as min');
  assert_equals(sanitized('range', {}, '150'), '100');
  assert_equals(sanitized('range', {}, '-5'), '0');
  assert_equals(sanitized('range', {}, 'abc'), '50');
  assert_equals(sanitized('range', {step: '10'}, '33'), '30');
  assert_equals(sanitized('range', {step: '10'}, '35'), '40');
  assert_equals(sanitized('range', {step: '0.1'}, '0.34'), '0.3');
  assert_equals(sanitized('range', {step: 'any'}, '33.3333'), '33.3333');
  assert_equals(sanitized('range', {min: '5', step: '10'}, '12'), '15');
  var r = input('range'); r.value = '20'; r.setAttribute('max', '10');
  assert_equals(r.value, '10', 'changing max re-sanitizes the value');
}, 'range value sanitization and default value');

test(function() {
  assert_equals(input('color').value, '#000000');
  assert_equals(sanitized('color', {}, '#ABCDEF'), '#abcdef');
  assert_equals(sanitized('color', {}, '#abc'), '#aabbcc', 'Chrome accepts any CSS color and keeps its opaque sRGB channels');
  assert_equals(sanitized('color', {}, 'red'), '#ff0000');
  assert_equals(sanitized('color', {}, 'rgba(1, 2, 3, 0.5)'), '#010203');
  assert_equals(sanitized('color', {}, 'bogus'), '#000000');
  assert_equals(sanitized('color', {}, '#12345g'), '#000000');
  assert_equals(sanitized('color', {}, ' #123456'), '#000000', 'surrounding whitespace is not allowed');
}, 'color value sanitization');

test(function() {
  var good = {
    date: ['2011-11-18', '0001-01-01', '2012-02-29', '10000-01-01'],
    month: ['2011-11', '0001-12', '12345-06'],
    week: ['2011-W46', '2015-W53', '2016-W52'],
    time: ['00:00', '23:59', '12:30:45', '12:30:45.1', '12:30:45.12', '12:30:45.123'],
    'datetime-local': ['2011-11-18T14:54', '2011-11-18T14:54:39.929', '2011-11-18 14:54']
  };
  var bad = {
    date: ['2011-13-01', '2011-02-30', '2011-2-3', '2011/11/18', '0000-01-01', '2011-11-18T10:00', ' 2011-11-18', '2011-11-18 ', '2013-02-29', ''],
    month: ['2011-00', '2011-13', '2011-1', '0000-01', '2011-11-01'],
    week: ['2011-W00', '2011-W53', '2011-W54', '2011-w46', '2011-46', '2016-W53'],
    time: ['24:00', '12:60', '12:30:60', '1:30', '12:30:4', '12:30:45.', '12:30:45.1234', '12:30:', 'noon'],
    'datetime-local': ['2011-11-18', '2011-11-18T24:00', '2011-11-18T14', '2011-11-18T14:54Z', '2011-11-18t14:54']
  };
  Object.keys(good).forEach(function(t) { good[t].forEach(function(v) { assert_equals(sanitized(t, {}, v).length > 0, true, t + ' ' + v + ' is valid'); }); });
  Object.keys(bad).forEach(function(t) { bad[t].forEach(function(v) { assert_equals(sanitized(t, {}, v), '', t + ' ' + JSON.stringify(v) + ' is invalid'); }); });
  assert_equals(sanitized('datetime-local', {}, '2011-11-18 14:54'), '2011-11-18T14:54', 'space separator is normalized');
  assert_equals(sanitized('datetime-local', {}, '2011-11-18T14:54:00'), '2011-11-18T14:54', 'zero seconds are dropped');
  assert_equals(sanitized('datetime-local', {}, '2011-11-18T14:54:39.900'), '2011-11-18T14:54:39.9', 'fraction is shortened');
  assert_equals(sanitized('time', {}, '12:30:00'), '12:30:00', 'time values are not normalized');
}, 'date and time value sanitization tables');

test(function() {
  ['checkbox', 'radio', 'hidden', 'submit', 'image', 'reset', 'button'].forEach(function(t) {
    var i = input(t);
    var def = (t === 'checkbox' || t === 'radio') ? 'on' : '';
    assert_equals(i.value, def, t + ' default');
    i.value = 'x\ny';
    assert_equals(i.value, 'x\ny', t + ' value is not sanitized');
    assert_equals(i.getAttribute('value'), 'x\ny', t + ' sets the attribute (default and default/on modes)');
    assert_equals(i.defaultValue, 'x\ny');
  });
  var f = input('file');
  assert_equals(f.value, '');
  f.value = '';
  assert_throws_dom('InvalidStateError', function() { f.value = 'x'; });
}, 'value modes: default, default/on and filename');

test(function() {
  var t = input('text', {value: 'abc'});
  assert_equals(t.value, 'abc'); assert_equals(t.defaultValue, 'abc');
  t.setAttribute('value', 'def'); assert_equals(t.value, 'def', 'follows the attribute until dirty');
  t.value = 'xyz'; assert_equals(t.getAttribute('value'), 'def');
  t.setAttribute('value', 'ghi'); assert_equals(t.value, 'xyz', 'dirty value flag stops following');
  t.defaultValue = 'jkl'; assert_equals(t.getAttribute('value'), 'jkl');
  t.removeAttribute('value'); assert_equals(t.value, 'xyz'); assert_equals(t.defaultValue, '');
  var u = input('text'); u.value = null; assert_equals(u.value, '', 'LegacyNullToEmptyString');
  u.value = undefined; assert_equals(u.value, 'undefined');
  u.value = 42; assert_equals(u.value, '42');
}, 'value, defaultValue and the dirty value flag');

test(function() {
  var i = input('text', {value: 'abc'});
  i.type = 'checkbox';
  assert_equals(i.value, 'abc', 'value -> default/on: the attribute holds the value');
  i.type = 'text';
  assert_equals(i.value, 'abc');
  i.value = 'typed'; i.type = 'hidden';
  assert_equals(i.getAttribute('value'), 'typed', 'value -> default stores the value in the attribute');
  assert_equals(i.value, 'typed');
  i.type = 'text'; assert_equals(i.value, 'typed');
  var n = input('text', {value: 'abc'}); n.type = 'number'; assert_equals(n.value, '', 'sanitized on type change');
  var d = input('text', {value: '2011-11-18'}); d.type = 'date'; assert_equals(d.value, '2011-11-18');
  d.type = 'text'; assert_equals(d.value, '2011-11-18');
  var r = input('text', {value: '500'}); r.type = 'range'; assert_equals(r.value, '100');
  var f = input('text', {value: 'abc'}); f.type = 'file'; assert_equals(f.value, ''); f.type = 'text'; assert_equals(f.value, 'abc', 'leaving the file state restores the value attribute (Chrome)');
  var p = input('number'); p.value = '12'; p.type = 'text'; assert_equals(p.value, '12');
}, 'type attribute change rules');

test(function() {
  var i = input('text'); assert_equals(i.defaultChecked, false); assert_equals(i.checked, false);
  i.setAttribute('checked', ''); assert_equals(i.defaultChecked, true); assert_equals(i.checked, true, 'follows the attribute until dirty');
  i.checked = false; i.setAttribute('checked', 'x'); assert_equals(i.checked, false, 'dirty checkedness');
  i.defaultChecked = false; assert_false(i.hasAttribute('checked'));
  var c = input('checkbox', {checked: ''}); assert_true(c.checked);
  var clone = c.cloneNode(); assert_true(clone.checked); c.checked = false; assert_false(c.cloneNode().checked, 'cloning copies checkedness');
  c.indeterminate = true; assert_true(c.indeterminate);
}, 'checkedness');

test(function() {
  var i = input('text');
  assert_equals(i.autocomplete, ''); i.autocomplete = 'off'; assert_equals(i.getAttribute('autocomplete'), 'off');
  assert_equals(i.formEnctype, ''); i.formEnctype = 'MULTIPART/FORM-DATA'; assert_equals(i.formEnctype, 'multipart/form-data');
  i.formEnctype = 'x'; assert_equals(i.formEnctype, 'application/x-www-form-urlencoded');
  assert_equals(i.formMethod, ''); i.formMethod = 'POST'; assert_equals(i.formMethod, 'post'); i.formMethod = 'bogus'; assert_equals(i.formMethod, 'get');
  i.formNoValidate = true; assert_true(i.hasAttribute('formnovalidate'));
  i.formTarget = '_blank'; assert_equals(i.getAttribute('formtarget'), '_blank');
  assert_equals(i.formAction, '', 'empty formaction gives the document URL; Chrome gives "" for about:blank');
  i.formAction = 'http://example.test/a b'; assert_equals(i.formAction, 'http://example.test/a%20b');
  assert_equals(i.maxLength, -1); i.maxLength = 5; assert_equals(i.getAttribute('maxlength'), '5');
  i.setAttribute('maxlength', '-3'); assert_equals(i.maxLength, -1);
  assert_throws_dom('IndexSizeError', function() { i.maxLength = -2; });
  assert_equals(i.minLength, -1); i.minLength = 2; assert_equals(i.minLength, 2);
  i.placeholder = 'p'; i.readOnly = true; i.required = true; i.multiple = true; i.name = 'n'; i.alt = 'a'; i.accept = 'image/*'; i.pattern = 'x+'; i.dirName = 'd.dir';
  ['placeholder','readonly','required','multiple','name','alt','accept','pattern','dirname'].forEach(function(a) { assert_true(i.hasAttribute(a), a); });
  i.disabled = true; assert_true(i.hasAttribute('disabled'));
  i.width = 20; i.height = 30; assert_equals(i.getAttribute('width'), '20'); assert_equals(i.width, 20);
  i.src = 'x.png'; assert_true(i.src.indexOf('x.png') >= 0); assert_equals(i.getAttribute('src'), 'x.png');
  i.min = '1'; i.max = '9'; i.step = '2'; i.list = null;
  assert_equals(i.colorSpace, 'limited-srgb'); i.colorSpace = 'display-p3'; assert_equals(i.colorSpace, 'display-p3');
}, 'content attribute reflection');
