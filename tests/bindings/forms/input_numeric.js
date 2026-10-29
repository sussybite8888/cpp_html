// valueAsNumber, min/max/step, stepUp/stepDown for number, range and the date/time types (HTML §4.10.5.1.x, §4.10.5.4).
function input(type, attrs, value) {
  var i = document.createElement('input');
  i.setAttribute('type', type);
  for (var k in (attrs || {})) i.setAttribute(k, attrs[k]);
  if (value !== undefined) i.value = value;
  return i;
}

test(function() {
  assert_equals(input('number', {}, '12.5').valueAsNumber, 12.5);
  assert_true(isNaN(input('number').valueAsNumber), 'empty is NaN');
  assert_equals(input('range', {}, '30').valueAsNumber, 30);
  assert_equals(input('date', {}, '1970-01-02').valueAsNumber, 86400000);
  assert_equals(input('date', {}, '2000-02-29').valueAsNumber, 951782400000);
  assert_equals(input('date', {}, '0001-01-01').valueAsNumber, -62135596800000);
  assert_equals(input('month', {}, '1970-02').valueAsNumber, 1);
  assert_equals(input('month', {}, '1969-12').valueAsNumber, -1);
  assert_equals(input('month', {}, '2011-11').valueAsNumber, 41 * 12 + 10);
  assert_equals(input('week', {}, '1970-W02').valueAsNumber, 345600000, 'ms of the Monday of week 2');
  assert_equals(input('week', {}, '1970-W01').valueAsNumber, -259200000);
  assert_equals(input('week', {}, '2015-W53').valueAsNumber, Date.UTC(2015, 11, 28));
  assert_equals(input('time', {}, '01:02:03.004').valueAsNumber, 3723004);
  assert_equals(input('time', {}, '23:59').valueAsNumber, 86340000);
  assert_equals(input('datetime-local', {}, '1970-01-01T00:00:01').valueAsNumber, 1000);
  assert_equals(input('datetime-local', {}, '2011-11-18T14:54:39.929').valueAsNumber, Date.UTC(2011, 10, 18, 14, 54, 39, 929));
  ['text', 'checkbox', 'email', 'color', 'file', 'hidden'].forEach(function(t) {
    assert_true(isNaN(input(t).valueAsNumber), t);
    assert_throws_dom('InvalidStateError', function() { input(t).valueAsNumber = 1; }, t);
  });
}, 'valueAsNumber getter');

test(function() {
  var n = input('number'); n.valueAsNumber = 5; assert_equals(n.value, '5');
  n.valueAsNumber = 1.25; assert_equals(n.value, '1.25');
  n.valueAsNumber = NaN; assert_equals(n.value, '');
  assert_throws_js(TypeError, function() { n.valueAsNumber = Infinity; });
  assert_throws_js(TypeError, function() { n.valueAsNumber = -Infinity; });
  var d = input('date'); d.valueAsNumber = 86400000; assert_equals(d.value, '1970-01-02');
  d.valueAsNumber = -62135596800000; assert_equals(d.value, '0001-01-01');
  d.valueAsNumber = 1e18; assert_equals(d.value, '', 'out of range gives the empty string');
  var m = input('month'); m.valueAsNumber = 14; assert_equals(m.value, '1971-03'); m.valueAsNumber = -1; assert_equals(m.value, '1969-12');
  var w = input('week'); w.valueAsNumber = 345600000; assert_equals(w.value, '1970-W02');
  w.valueAsNumber = Date.UTC(2015, 11, 31); assert_equals(w.value, '2015-W53'); w.valueAsNumber = Date.UTC(2021, 0, 1); assert_equals(w.value, '2020-W53');
  var t = input('time'); t.valueAsNumber = 3600000; assert_equals(t.value, '01:00'); t.valueAsNumber = 3723004; assert_equals(t.value, '01:02:03.004');
  t.valueAsNumber = 90000000; assert_equals(t.value, '01:00', 'time wraps at 24 hours');
  var l = input('datetime-local'); l.valueAsNumber = Date.UTC(2011, 10, 18, 14, 54); assert_equals(l.value, '2011-11-18T14:54');
  var r = input('range'); r.valueAsNumber = 500; assert_equals(r.value, '100'); r.valueAsNumber = 33; assert_equals(r.value, '33');
}, 'valueAsNumber setter');

function step(type, attrs, value, op, n) {
  var i = input(type, attrs, value);
  i[op](n === undefined ? undefined : n);
  return i.value;
}

test(function() {
  assert_equals(step('number', {}, '5', 'stepUp'), '6');
  assert_equals(step('number', {}, '5', 'stepDown'), '4');
  assert_equals(step('number', {}, '5', 'stepUp', 3), '8');
  assert_equals(step('number', {}, '5', 'stepDown', 7), '-2');
  assert_equals(step('number', {}, '5', 'stepUp', -2), '3', 'a negative n goes the other way');
  assert_equals(step('number', {}, '', 'stepUp'), '1', 'empty counts as 0');
  assert_equals(step('number', {}, '5.5', 'stepUp'), '6', 'unaligned values snap to the next valid value');
  assert_equals(step('number', {}, '5.5', 'stepDown'), '5');
  assert_equals(step('number', {step: '0.1'}, '0.2', 'stepUp'), '0.3');
  assert_equals(step('number', {step: '0.1'}, '0.7', 'stepUp', 2), '0.9');
  assert_equals(step('number', {step: '2', min: '1'}, '1', 'stepUp'), '3');
  assert_equals(step('number', {step: '2', min: '1'}, '2', 'stepUp'), '3');
  assert_equals(step('number', {step: '2', min: '1'}, '2', 'stepDown'), '1');
  assert_equals(step('number', {min: '0', max: '10'}, '10', 'stepUp'), '10', 'at the maximum nothing changes');
  assert_equals(step('number', {min: '0', max: '10'}, '9.5', 'stepUp'), '10');
  assert_equals(step('number', {min: '0', max: '10'}, '0', 'stepDown'), '0');
  assert_equals(step('number', {min: '5'}, '', 'stepUp'), '5', 'clamped up to the minimum');
  assert_equals(step('number', {max: '5'}, '9', 'stepUp'), '9', 'a value above max is not moved up');
  assert_equals(step('number', {max: '5'}, '9', 'stepDown'), '5');
  assert_equals(step('number', {min: '10', max: '5'}, '7', 'stepUp'), '7', 'min above max: nothing happens');
  assert_equals(step('number', {min: '0.5', max: '0.9'}, '', 'stepUp'), '0.5', 'the minimum is always a valid value');
  assert_throws_dom('InvalidStateError', function() { input('number', {step: 'any'}, '5').stepUp(); });
  assert_throws_dom('InvalidStateError', function() { input('text', {}, '5').stepUp(); });
  assert_throws_dom('InvalidStateError', function() { input('checkbox').stepDown(); });
  assert_equals(step('range', {}, '50', 'stepUp'), '51');
  assert_equals(step('range', {}, '100', 'stepUp'), '100');
  assert_equals(step('range', {step: '25'}, '50', 'stepDown'), '25');
  assert_equals(step('range', {min: '10', max: '20', step: '5'}, '10', 'stepDown'), '10');
}, 'stepUp and stepDown for number and range');

test(function() {
  assert_equals(step('date', {}, '2011-11-18', 'stepUp'), '2011-11-19');
  assert_equals(step('date', {}, '2011-11-30', 'stepUp'), '2011-12-01');
  assert_equals(step('date', {}, '2012-02-28', 'stepUp', 2), '2012-03-01');
  assert_equals(step('date', {step: '7'}, '2011-11-18', 'stepDown'), '2011-11-17', 'unaligned: snaps down to the multiple of 7 days since 1970-01-01');
  assert_equals(step('date', {step: '7'}, '2011-11-17', 'stepDown'), '2011-11-10');
  assert_equals(step('date', {}, '', 'stepUp'), '1970-01-02', 'empty counts as 0 = 1970-01-01');
  assert_equals(step('month', {}, '2011-12', 'stepUp'), '2012-01');
  assert_equals(step('month', {}, '2011-01', 'stepDown'), '2010-12');
  assert_equals(step('month', {step: '3'}, '2011-01', 'stepUp'), '2011-04');
  assert_equals(step('week', {}, '2011-W46', 'stepUp'), '2011-W47');
  assert_equals(step('week', {}, '2015-W53', 'stepUp'), '2016-W01');
  assert_equals(step('time', {}, '12:30', 'stepUp'), '12:31');
  assert_equals(step('time', {step: '1'}, '12:30', 'stepUp'), '12:30:01');
  assert_equals(step('time', {step: '0.5'}, '12:30', 'stepUp'), '12:30:00.500');
  assert_equals(step('time', {max: '12:30'}, '12:30', 'stepUp'), '12:30');
  assert_equals(step('datetime-local', {}, '2011-11-18T14:54', 'stepUp'), '2011-11-18T14:55');
  assert_equals(step('datetime-local', {step: '86400'}, '2011-11-18T00:00', 'stepUp'), '2011-11-19T00:00');
  assert_equals(step('date', {min: '2011-11-20'}, '2011-11-18', 'stepUp'), '2011-11-20');
}, 'stepUp and stepDown for date and time types');

test(function() {
  // The step base is min, else the value attribute, else 0 (§4.10.5.2.x); a value off the base snaps in the stepping direction.
  assert_equals(step('number', {step: '3', value: '1'}, '5', 'stepUp'), '7', 'base 1: valid values are 1, 4, 7');
  assert_equals(step('number', {step: '3', value: '1'}, '5', 'stepDown'), '4');
  assert_equals(step('number', {step: '3', min: '2', value: '1'}, '5', 'stepDown'), '2', 'min wins over the value attribute: base 2, 5 is valid, stepping down gives 2');
}, 'step base');
