// Constraint validation (HTML §4.10.20): validity flags per type, willValidate, custom validity, invalid events,
// validation messages, form.checkValidity() and fieldset/datalist/readonly/disabled barring.
function input(type, attrs, value) {
  var i = document.createElement('input');
  if (type) i.setAttribute('type', type);
  for (var k in (attrs || {})) i.setAttribute(k, attrs[k]);
  if (value !== undefined) i.value = value;
  return i;
}
function flags(el) {
  var v = el.validity, out = [];
  ['valueMissing','typeMismatch','patternMismatch','tooLong','tooShort','rangeUnderflow','rangeOverflow','stepMismatch','badInput','customError'].forEach(function(f) { if (v[f]) out.push(f); });
  return out.join(',');
}

test(function() {
  var i = input('text');
  var v = i.validity;
  assert_true(v instanceof ValidityState);
  assert_true(v === i.validity, 'validity is [SameObject]');
  assert_true(v.valid); assert_true(i.willValidate); assert_true(i.checkValidity());
  i.required = true;
  assert_false(v.valid, 'validity is live'); assert_true(v.valueMissing);
  assert_equals(i.validationMessage, 'Please fill out this field.');
  i.value = 'x'; assert_true(v.valid); assert_equals(i.validationMessage, '');
}, 'ValidityState is live and valid by default');

test(function() {
  ['text', 'search', 'tel', 'url', 'email', 'password', 'date', 'month', 'week', 'time', 'datetime-local', 'number'].forEach(function(t) {
    assert_equals(flags(input(t, {required: ''})), 'valueMissing', t + ' required empty');
    var filled = {text: 'a', search: 'a', tel: '1', url: 'http://a.test/', email: 'a@b.test', password: 'p', date: '2011-11-18', month: '2011-11', week: '2011-W46', time: '12:00', 'datetime-local': '2011-11-18T12:00', number: '1'};
    assert_equals(flags(input(t, {required: ''}, filled[t])), '', t + ' required filled');
    assert_equals(flags(input(t, {required: '', readonly: ''})), '', t + ' readonly is barred');
    assert_false(input(t, {readonly: ''}).willValidate, t + ' readonly: willValidate false');
    assert_equals(flags(input(t, {required: '', disabled: ''})), '', t + ' disabled is not mutable');
    assert_false(input(t, {required: '', disabled: ''}).willValidate, t + ' disabled does not validate');
  });
  ['hidden', 'range', 'color', 'submit', 'image', 'reset', 'button'].forEach(function(t) {
    assert_equals(flags(input(t, {required: ''})), '', t + ': required does not apply');
  });
  assert_false(input('hidden').willValidate); assert_false(input('reset').willValidate); assert_false(input('button').willValidate);
  assert_true(input('submit').willValidate); assert_false(input('image').willValidate, 'image buttons are barred (Blink)'); assert_true(input('range').willValidate);
  var c = input('checkbox', {required: ''});
  assert_equals(flags(c), 'valueMissing'); c.checked = true; assert_equals(flags(c), '');
  assert_equals(input('checkbox', {required: ''}).validationMessage, 'Please check this box if you want to proceed.');
  assert_equals(flags(input('file', {required: ''})), 'valueMissing');
  assert_equals(input('file', {required: ''}).validationMessage, 'Please select a file.');
}, 'valueMissing per type, readonly, disabled');

test(function() {
  var form = document.createElement('form');
  var a = input('radio', {name: 'g', required: ''}), b = input('radio', {name: 'g'}), c = input('radio', {name: 'h', required: ''});
  form.append(a, b, c);
  assert_equals(flags(a), 'valueMissing'); assert_equals(flags(b), 'valueMissing', 'the group is required when any member is');
  assert_equals(flags(c), 'valueMissing');
  b.checked = true;
  assert_equals(flags(a), ''); assert_equals(flags(b), ''); assert_equals(flags(c), 'valueMissing', 'another group');
  assert_equals(a.validationMessage, '');
  assert_equals(c.validationMessage, 'Please select one of these options.');
}, 'radio group valueMissing');

test(function() {
  var cases = [
    ['email', {}, 'a', true], ['email', {}, 'a@b', false], ['email', {}, 'a@b.test', false], ['email', {}, 'a@', true], ['email', {}, '@b.test', true],
    ['email', {}, 'a b@c.test', true], ['email', {}, 'a@-b.test', true], ['email', {}, 'a@b..test', true], ['email', {}, "a.b+c!#$%&'*/=?^_`{|}~-@x.test", false],
    ['email', {multiple: ''}, 'a@b.test, c@d.test', false], ['email', {multiple: ''}, 'a@b.test, c', true], ['email', {}, 'a@b.test,c@d.test', true],
    ['email', {}, '', false],
    ['url', {}, 'http://example.test/', false], ['url', {}, 'example.test', true], ['url', {}, 'mailto:a@b.test', false], ['url', {}, 'http://', true], ['url', {}, '/relative', true],
    ['url', {}, '', false]
  ];
  cases.forEach(function(c) {
    var i = input(c[0], c[1], c[2]);
    assert_equals(i.validity.typeMismatch, c[3], c[0] + ' ' + JSON.stringify(c[2]) + (c[1].multiple === '' ? ' multiple' : ''));
  });
  assert_equals(input('email', {}, 'abc').validationMessage, "Please include an '@' in the email address. 'abc' is missing an '@'.");
  assert_equals(input('email', {}, 'a@').validationMessage, 'Please enter an email address.');
  assert_equals(input('url', {}, 'abc').validationMessage, 'Please enter a URL.');
}, 'typeMismatch for email and url');

test(function() {
  var cases = [
    ['[a-z]+', 'abc', false], ['[a-z]+', 'abc1', true], ['[a-z]+', '', false], ['\\d{3}', '123', false], ['\\d{3}', '1234', true],
    ['a|b', 'a', false], ['a|b', 'ab', true], ['(ab)+', 'abab', false], ['(ab)+', 'aba', true], ['[^0-9]*', 'abc', false], ['[^0-9]*', 'ab1', true],
    ['.+@.+', 'x@y', false], ['colou?r', 'color', false], ['colou?r', 'colouur', true], ['\\w+', 'ab_1', false], ['\\s', ' ', false],
    ['a{2,3}', 'aa', false], ['a{2,3}', 'aaaa', true], ['(?:x|y)z', 'yz', false], ['(a)\\1', 'aa', false], ['[A-Z][a-z]*', 'Hello', false],
    ['(', 'x', false], ['[', 'x', false], ['*a', 'x', false], ['a{3,2}', 'x', false]
  ];
  cases.forEach(function(c) {
    var i = input('text', {pattern: c[0]}, c[1]);
    assert_equals(i.validity.patternMismatch, c[2], 'pattern ' + c[0] + ' vs ' + JSON.stringify(c[1]));
  });
  var t = input('text', {pattern: '[a-z]+', title: 'lowercase only'}, 'ABC');
  assert_equals(t.validationMessage, 'Please match the requested format: lowercase only');
  assert_equals(input('text', {pattern: '[a-z]+'}, 'ABC').validationMessage, 'Please match the requested format.');
  assert_false(input('number', {pattern: 'x'}, '5').validity.patternMismatch, 'pattern does not apply to number');
}, 'patternMismatch');

test(function() {
  // The length constraints only apply to values edited by the user, so scripted values never trigger them.
  var i = input('text', {maxlength: '2', minlength: '4'}, 'abcdef');
  assert_false(i.validity.tooLong); assert_false(i.validity.tooShort);
  var t = document.createElement('textarea'); t.setAttribute('maxlength', '1'); t.value = 'abc';
  assert_false(t.validity.tooLong);
}, 'tooLong and tooShort need a user edit');

test(function() {
  var n = function(a, v) { return input('number', a, v); };
  assert_equals(flags(n({min: '5'}, '3')), 'rangeUnderflow'); assert_equals(flags(n({min: '5'}, '5')), '');
  assert_equals(flags(n({max: '5'}, '7')), 'rangeOverflow'); assert_equals(flags(n({max: '5'}, '5')), '');
  assert_equals(flags(n({min: '1', max: '10', step: '2'}, '4')), 'stepMismatch');
  assert_equals(flags(n({min: '1', max: '10', step: '2'}, '5')), '');
  assert_equals(flags(n({step: '2'}, '3')), 'stepMismatch');
  assert_equals(flags(n({step: '0.1'}, '0.3')), '', 'decimal steps do not suffer from float error');
  assert_equals(flags(n({step: '0.1'}, '0.35')), 'stepMismatch');
  assert_equals(flags(n({step: 'any'}, '0.35')), '');
  assert_equals(flags(n({min: '1', step: '0.5'}, '1.25')), 'stepMismatch');
  assert_equals(flags(n({}, '1.5')), 'stepMismatch', 'the default step is 1');
  assert_equals(flags(n({min: '10', max: '5'}, '7')), 'rangeUnderflow,rangeOverflow', 'a reversed range');
  assert_equals(flags(n({min: 'x', max: 'y'}, '7')), '', 'invalid min and max are ignored');
  assert_equals(flags(input('date', {min: '2011-01-01', max: '2011-12-31'}, '2010-12-31')), 'rangeUnderflow');
  assert_equals(flags(input('date', {min: '2011-01-01', max: '2011-12-31'}, '2012-01-01')), 'rangeOverflow');
  assert_equals(flags(input('date', {step: '7'}, '1970-01-09')), 'stepMismatch');
  assert_equals(flags(input('date', {step: '7'}, '1970-01-08')), '');
  assert_equals(flags(input('month', {min: '2011-05'}, '2011-04')), 'rangeUnderflow');
  assert_equals(flags(input('week', {max: '2011-W10'}, '2011-W11')), 'rangeOverflow');
  assert_equals(flags(input('week', {}, '1970-W02')), '', 'week step base is the Monday of 1970-W01');
  assert_equals(flags(input('time', {min: '09:00', max: '17:00'}, '08:59')), 'rangeUnderflow');
  assert_equals(flags(input('time', {min: '22:00', max: '06:00'}, '12:00')), 'rangeUnderflow,rangeOverflow', 'reversed time range wraps over midnight');
  assert_equals(flags(input('time', {min: '22:00', max: '06:00'}, '23:00')), '');
  assert_equals(flags(input('time', {}, '12:30:15')), 'stepMismatch', 'default time step is 60 seconds');
  assert_equals(flags(input('time', {step: '1'}, '12:30:15')), '');
  assert_equals(flags(input('datetime-local', {}, '2011-11-18T12:30:15')), 'stepMismatch');
  assert_equals(flags(input('range', {}, '70')), '');
  assert_equals(n({min: '5'}, '3').validationMessage, 'Value must be greater than or equal to 5.');
  assert_equals(n({max: '5'}, '7').validationMessage, 'Value must be less than or equal to 5.');
  assert_equals(n({step: '2'}, '3').validationMessage, 'Please enter a valid value. The two nearest valid values are 2 and 4.');
  assert_equals(input('date', {min: '2011-01-01'}, '2010-12-31').validationMessage, 'Value must be 01/01/2011 or later.');
}, 'rangeUnderflow, rangeOverflow and stepMismatch');

test(function() {
  var i = input('text');
  var events = [];
  i.addEventListener('invalid', function(e) { events.push([e.type, e.bubbles, e.cancelable, e.target === i]); });
  assert_true(i.checkValidity()); assert_equals(events.length, 0);
  i.setCustomValidity('nope');
  assert_true(i.validity.customError); assert_false(i.validity.valid);
  assert_equals(i.validationMessage, 'nope'); assert_equals(flags(i), 'customError');
  assert_false(i.checkValidity());
  assert_equals(events.length, 1); assert_equals(events[0].join(), 'invalid,false,true,true');
  assert_false(i.reportValidity()); assert_equals(events.length, 2);
  i.setCustomValidity(''); assert_true(i.validity.valid); assert_true(i.checkValidity()); assert_equals(events.length, 2);
  var d = input('text', {disabled: ''}); d.setCustomValidity('x');
  d.addEventListener('invalid', function() { events.push('bad'); });
  assert_true(d.checkValidity(), 'barred elements are valid'); assert_equals(d.validationMessage, '');
  assert_equals(events.length, 2);
}, 'custom validity and invalid events');

test(function() {
  var form = document.createElement('form');
  var a = input('text', {required: '', name: 'a'}), b = input('text', {name: 'b'}), c = input('email', {name: 'c'}, 'bad');
  var s = document.createElement('select'); s.required = true; s.name = 's';
  var o = document.createElement('option'); o.value = ''; s.appendChild(o);
  var ta = document.createElement('textarea'); ta.required = true;
  form.append(a, b, c, s, ta);
  var invalid = [];
  form.addEventListener('invalid', function(e) { invalid.push(e.target.localName + (e.target.name || '')); }, true);
  assert_false(form.checkValidity());
  assert_equals(invalid.join(), 'inputa,inputc,selects,textarea', 'every invalid control fires invalid in tree order');
  a.value = 'x'; c.value = 'c@d.test'; s.value = 'ok'; ta.value = 'x';
  var o2 = document.createElement('option'); o2.value = 'ok'; s.appendChild(o2); s.value = 'ok';
  invalid.length = 0;
  assert_true(form.checkValidity()); assert_equals(invalid.length, 0);
  assert_true(form.reportValidity());
}, 'form.checkValidity() visits every control');

test(function() {
  var fs = document.createElement('fieldset');
  assert_false(fs.willValidate); assert_true(fs.checkValidity()); assert_true(fs.validity.valid); assert_equals(fs.validationMessage, '');
  assert_equals(fs.type, 'fieldset');
  var dl = document.createElement('datalist'), i = input('text', {required: ''});
  dl.appendChild(i);
  assert_false(i.willValidate, 'descendants of a datalist are barred');
  var out = document.createElement('output'); assert_false(out.willValidate); assert_true(out.checkValidity());
  var b = document.createElement('button'); assert_true(b.willValidate); b.type = 'button'; assert_false(b.willValidate); b.type = 'reset'; assert_false(b.willValidate);
  var sel = document.createElement('select'); assert_true(sel.willValidate);
  var f = document.createElement('fieldset'); f.disabled = true; var inner = input('text', {required: ''}); f.appendChild(inner);
  assert_false(inner.willValidate, 'disabled through the fieldset');
  f.disabled = false; assert_true(inner.willValidate);
}, 'barred from constraint validation');
