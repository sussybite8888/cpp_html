// textarea, input selection APIs, output, progress, meter, fieldset, legend (HTML §4.10.11-§4.10.16, §4.10.18.6).
var doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
var ROOT = doc.documentElement;
function el(tag, attrs) {
  var e = doc.createElement(tag);
  for (var k in (attrs || {})) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var t = el('textarea');
  assert_true(t instanceof HTMLTextAreaElement); assert_equals(t.type, 'textarea'); assert_equals(t.value, ''); assert_equals(t.defaultValue, '');
  assert_equals(t.cols, 20); assert_equals(t.rows, 2);
  t.cols = 40; t.rows = 5; assert_equals(t.getAttribute('cols'), '40'); assert_equals(t.rows, 5);
  t.cols = 0; assert_equals(t.getAttribute('cols'), '20', 'ReflectPositiveWithFallback stores the default for 0'); t.rows = 0; assert_equals(t.getAttribute('rows'), '2');
  t.cols = 40; t.rows = 5;
  t.setAttribute('cols', '-3'); assert_equals(t.cols, 20); t.setAttribute('rows', 'x'); assert_equals(t.rows, 2);
  t.textContent = 'one\r\ntwo\rthree\nfour';
  assert_equals(t.defaultValue, 'one\r\ntwo\rthree\nfour', 'defaultValue is the child text content');
  assert_equals(t.value, 'one\ntwo\nthree\nfour', 'the API value normalizes newlines to LF');
  assert_equals(t.textLength, 'one\ntwo\nthree\nfour'.length);
  t.defaultValue = 'dv'; assert_equals(t.value, 'dv'); assert_equals(t.textContent, 'dv');
  t.value = 'typed\r\nx'; assert_equals(t.value, 'typed\nx'); assert_equals(t.textLength, 7);
  t.defaultValue = 'changed'; assert_equals(t.value, 'typed\nx', 'a dirty value ignores later default value changes');
  t.value = null; assert_equals(t.value, '', 'LegacyNullToEmptyString');
  t.wrap = 'hard'; t.placeholder = 'p'; t.dirName = 'd'; t.maxLength = 10; t.minLength = 1; t.readOnly = true; t.required = true; t.name = 'n'; t.disabled = true;
  assert_equals(t.maxLength, 10); assert_throws_dom('IndexSizeError', function() { t.maxLength = -1; });
  t.autocomplete = 'off'; assert_equals(t.getAttribute('autocomplete'), 'off');
  var c = el('textarea'); c.value = 'v'; c.defaultValue = 'd'; assert_equals(c.cloneNode().value, 'v', 'cloning copies a dirty value');
}, 'textarea value, defaultValue, cols and rows');

test(function() {
  var t = el('textarea'); t.value = 'hello world';
  assert_equals(t.selectionStart, 11, 'setting the value moves the cursor to the end'); assert_equals(t.selectionEnd, 11); assert_equals(t.selectionDirection, 'none');
  t.setSelectionRange(2, 5); assert_equals(t.selectionStart, 2); assert_equals(t.selectionEnd, 5);
  t.setSelectionRange(3, 100, 'backward'); assert_equals(t.selectionEnd, 11); assert_equals(t.selectionDirection, 'backward');
  t.setSelectionRange(8, 2); assert_equals(t.selectionStart, 2); assert_equals(t.selectionEnd, 2, 'end below start collapses to start');
  t.select(); assert_equals(t.selectionStart, 0); assert_equals(t.selectionEnd, 11);
  t.selectionStart = 4; assert_equals(t.selectionStart, 4); assert_equals(t.selectionEnd, 11);
  t.selectionEnd = 2; assert_equals(t.selectionStart, 2, 'selectionEnd below start pulls start along'); assert_equals(t.selectionEnd, 2);
  t.selectionDirection = 'forward'; assert_equals(t.selectionDirection, 'forward');
  t.setRangeText('XY', 0, 5, 'preserve'); assert_equals(t.value, 'XY world'); 
  t.setSelectionRange(0, 8); t.setRangeText('A', 2, 4, 'select'); assert_equals(t.value, 'XYAorld'); assert_equals(t.selectionStart, 2); assert_equals(t.selectionEnd, 3);
  t.setRangeText('B', 0, 1, 'start'); assert_equals(t.selectionStart, 0); assert_equals(t.selectionEnd, 0);
  t.setRangeText('C', 0, 0, 'end'); assert_equals(t.selectionStart, 1); assert_equals(t.selectionEnd, 1);
  t.value = 'abcdef'; t.setSelectionRange(1, 3);
  t.setRangeText('ZZZZ'); assert_equals(t.value, 'aZZZZdef', 'one-argument form replaces the selection'); assert_equals(t.selectionStart, 1); assert_equals(t.selectionEnd, 5);
  t.value = 'abcdef'; t.setSelectionRange(4, 6); t.setRangeText('-', 0, 2); assert_equals(t.value, '-cdef'); assert_equals(t.selectionStart, 3, 'preserve shifts a selection after the replaced range'); assert_equals(t.selectionEnd, 5);
  assert_throws_dom('IndexSizeError', function() { t.setRangeText('x', 3, 1); });
  t.value = 'abc'; t.setRangeText('Q', 10, 20); assert_equals(t.value, 'abcQ', 'start and end clamp to the value length');
}, 'textarea selection and setRangeText');

test(function() {
  var i = el('input', {type: 'text', value: 'hello world'});
  assert_equals(i.selectionStart, 0, 'initial selection'); assert_equals(i.selectionEnd, 0);
  i.value = 'hello there'; assert_equals(i.selectionStart, 11, 'a changed value moves the cursor to the end');
  i.setSelectionRange(1, 4); assert_equals(i.selectionStart, 1); assert_equals(i.selectionEnd, 4); assert_equals(i.selectionDirection, 'none');
  i.setSelectionRange(1, 4, 'forward'); assert_equals(i.selectionDirection, 'forward');
  i.setRangeText('J', 0, 1); assert_equals(i.value, 'Jello there');
  i.select(); assert_equals(i.selectionEnd, 11);
  i.selectionStart = null; assert_equals(i.selectionStart, 0);
  ['text', 'search', 'tel', 'url', 'password'].forEach(function(t) { var x = el('input', {type: t}); assert_equals(x.selectionStart, 0, t); x.setSelectionRange(0, 0); });
  ['email', 'number', 'date', 'checkbox', 'radio', 'range', 'color', 'file', 'hidden', 'submit'].forEach(function(t) {
    var x = el('input', {type: t});
    assert_equals(x.selectionStart, null, t); assert_equals(x.selectionEnd, null, t); assert_equals(x.selectionDirection, null, t);
    assert_throws_dom('InvalidStateError', function() { x.setSelectionRange(0, 0); }, t);
    assert_throws_dom('InvalidStateError', function() { x.setRangeText('x'); }, t);
    assert_throws_dom('InvalidStateError', function() { x.selectionStart = 1; }, t);
    x.select();
  });
}, 'input selection applies to some types only');

test(function() {
  var o = el('output');
  assert_equals(o.type, 'output'); assert_equals(o.value, ''); assert_equals(o.defaultValue, ''); assert_equals(o.name, '');
  o.defaultValue = 'dv'; assert_equals(o.value, 'dv'); assert_equals(o.textContent, 'dv');
  o.value = 'v1'; assert_equals(o.value, 'v1'); assert_equals(o.defaultValue, 'dv', 'the default value is remembered'); assert_equals(o.textContent, 'v1');
  o.defaultValue = 'dv2'; assert_equals(o.value, 'v1'); assert_equals(o.defaultValue, 'dv2');
  var f = el('form'); f.appendChild(o); f.reset(); assert_equals(o.value, 'dv2', 'reset restores the default value');
  o.value = 'v3'; o.name = 'result'; assert_equals(o.getAttribute('name'), 'result');
  assert_false(o.willValidate); assert_equals(o.form, f);
  var p = el('output'); p.textContent = 'initial'; assert_equals(p.defaultValue, 'initial'); assert_equals(p.value, 'initial');
}, 'output');

test(function() {
  var p = el('progress');
  assert_equals(p.max, 1); assert_equals(p.value, 0); assert_equals(p.position, -1, 'no value attribute: indeterminate');
  p.value = 0.5; assert_equals(p.getAttribute('value'), '0.5'); assert_equals(p.position, 0.5); p.max = 4; assert_equals(p.position, 0.125);
  p.value = 9; assert_equals(p.value, 4, 'clamped to max'); assert_equals(p.position, 1);
  p.value = -1; assert_equals(p.getAttribute('value'), '0'); 
  p.setAttribute('value', 'junk'); assert_equals(p.value, 0); assert_equals(p.position, 0, 'a value attribute that does not parse is still determinate (Chrome)');
  p.setAttribute('value', ' 1'); assert_equals(p.value, 1, 'leading whitespace is allowed'); p.removeAttribute('value'); assert_equals(p.position, -1);
  p.setAttribute('max', '-5'); assert_equals(p.max, 1); p.setAttribute('max', '0'); assert_equals(p.max, 1);
  p.max = 7; p.max = 0; p.max = -1; assert_equals(p.getAttribute('max'), '7', 'a non-positive maximum is ignored (Chrome)');
  assert_throws_js(TypeError, function() { p.value = Infinity; }); assert_throws_js(TypeError, function() { p.value = NaN; });
  assert_true(p.labels instanceof NodeList);
}, 'progress');

test(function() {
  var m = el('meter');
  assert_equals(m.min, 0); assert_equals(m.max, 1); assert_equals(m.value, 0); assert_equals(m.low, 0); assert_equals(m.high, 1); assert_equals(m.optimum, 0.5);
  m.min = 10; m.max = 20; assert_equals(m.value, 10, 'value defaults to 0 then clamps to min'); assert_equals(m.optimum, 15); assert_equals(m.low, 10); assert_equals(m.high, 20);
  m.value = 25; assert_equals(m.value, 20); m.value = 12; assert_equals(m.value, 12);
  m.low = 8; assert_equals(m.low, 10, 'low clamps to min'); m.low = 14; m.high = 12; assert_equals(m.high, 14, 'high is at least low');
  m.high = 100; assert_equals(m.high, 20); m.optimum = 3; assert_equals(m.optimum, 10);
  var n = el('meter', {min: '5', max: '2'}); assert_equals(n.max, 5, 'max below min acts as min');
  var j = el('meter', {value: 'x', min: 'y'}); assert_equals(j.min, 0); assert_equals(j.value, 0);
  assert_true(m.labels instanceof NodeList); assert_equals(m.labels.length, 0);
}, 'meter');

test(function() {
  var fs = el('fieldset'), lg1 = el('legend'), lg2 = el('legend'), a = el('input'), b = el('input'), c = el('input'), d = el('select');
  lg1.appendChild(a); lg2.appendChild(b); fs.append(lg1, lg2, c, d);
  assert_true(fs.elements instanceof HTMLCollection); assert_equals(fs.elements.length, 4); assert_true(fs.elements === fs.elements);
  assert_equals(fs.elements.item(0), a); assert_equals(fs.disabled, false);
  fs.disabled = true;
  var willValidate = function(x) { x.required = true; return x.willValidate; };
  assert_true(willValidate(a), 'controls inside the first legend are not disabled');
  assert_false(willValidate(b), 'controls inside a later legend are disabled');
  assert_false(willValidate(c)); assert_false(willValidate(d));
  fs.disabled = false; assert_true(willValidate(c));
  var outer = el('fieldset', {disabled: ''}), inner = el('fieldset'), x = el('input'); inner.appendChild(x); outer.appendChild(inner);
  x.required = true; assert_false(x.willValidate, 'disabled through nested fieldsets');
  inner.name = 'in'; assert_equals(inner.getAttribute('name'), 'in'); assert_equals(inner.form, null);
  var f = el('form'); f.appendChild(el('fieldset')); assert_equals(f.elements.length, 1);
}, 'fieldset, legend and disabled propagation');

test(function() {
  var b = el('button');
  assert_true(b instanceof HTMLButtonElement); assert_equals(b.type, 'submit'); b.type = 'RESET'; assert_equals(b.type, 'reset'); b.type = 'button'; assert_equals(b.type, 'button');
  b.type = 'menu'; assert_equals(b.type, 'submit', 'unknown types are submit'); b.setAttribute('type', 'bogus'); assert_equals(b.type, 'submit');
  assert_equals(b.value, ''); b.value = 'v'; assert_equals(b.getAttribute('value'), 'v'); b.name = 'n'; b.disabled = true;
  assert_equals(b.formAction, ''); b.formAction = 'http://example.test/a'; assert_equals(b.formAction, 'http://example.test/a');
  assert_equals(b.formEnctype, ''); b.formEnctype = 'text/plain'; assert_equals(b.formEnctype, 'text/plain'); b.formMethod = 'DIALOG'; assert_equals(b.formMethod, 'dialog');
  b.formNoValidate = true; b.formTarget = 't'; assert_true(b.hasAttribute('formnovalidate')); assert_equals(b.getAttribute('formtarget'), 't');
  assert_equals(b.command, ''); b.command = 'show-modal'; assert_equals(b.command, 'show-modal'); b.setAttribute('command', '--custom'); assert_equals(b.command, '--custom');
  b.setAttribute('command', 'nonsense'); assert_equals(b.command, '');
  assert_equals(b.popoverTargetAction, 'toggle'); b.popoverTargetAction = 'HIDE'; assert_equals(b.popoverTargetAction, 'hide'); b.popoverTargetAction = 'x'; assert_equals(b.popoverTargetAction, 'toggle');
  assert_equals(b.labels.length, 0); assert_true(b.validity.valid);
}, 'button');

test(function() {
  var l = el('label');
  assert_true(l instanceof HTMLLabelElement); assert_equals(l.htmlFor, ''); l.htmlFor = 'x'; assert_equals(l.getAttribute('for'), 'x'); assert_equals(l.form, null);
  var c = el('input', {id: 'x'}), f = el('form'); ROOT.appendChild(f); f.append(l, c);
  assert_equals(l.form, f, 'label.form is the labeled control form owner');
  var lg = el('legend'); assert_true(lg instanceof HTMLLegendElement); lg.align = 'left'; assert_equals(lg.getAttribute('align'), 'left');
  f.remove();
}, 'label and legend');
