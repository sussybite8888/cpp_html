// Hostile and large inputs stay bounded and never crash (sizes are kept small enough for the memory cap).
var doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
var ROOT = doc.documentElement;
function el(tag, attrs) {
  var e = doc.createElement(tag);
  for (var k in (attrs || {})) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var f = el('form'); ROOT.appendChild(f);
  for (var i = 0; i < 1500; i++) f.appendChild(el('input', {name: 'n' + (i % 50)}));
  assert_equals(f.elements.length, 1500); assert_equals(f.length, 1500);
  assert_true(f.n7 instanceof RadioNodeList); assert_equals(f.n7.length, 30);
  assert_equals(Object.getOwnPropertyNames(f).filter(function(n) { return isNaN(n); }).length >= 50, true);
  f.reset(); assert_true(f.checkValidity());
  f.remove();
}, 'a form with many controls');

test(function() {
  var f = el('form');
  for (var i = 0; i < 400; i++) f.appendChild(el('input', {type: 'radio', name: 'g', checked: ''}));
  var checked = 0; for (var j = 0; j < f.length; j++) if (f.elements.item(j).checked) checked++;
  assert_equals(checked, 1, 'a radio group has at most one checked member');
  assert_equals(f.elements.item(399).checked, true, 'the last checked radio wins');
}, 'a large radio group');

test(function() {
  var s = el('select');
  for (var i = 0; i < 2000; i++) { var o = el('option', {value: String(i)}); s.appendChild(o); }
  assert_equals(s.length, 2000); assert_equals(s.selectedIndex, 0);
  s.selectedIndex = 1999; assert_equals(s.value, '1999');
  s.length = 10; assert_equals(s.length, 10); assert_equals(s.selectedIndex, 0, 'removing the selected option selects the first one again');
  s.length = 100000; assert_equals(s.length, 100000);
  s.length = 100001; assert_equals(s.length, 100000, 'lengths above 100000 are ignored');
}, 'a select with many options');

test(function() {
  var big = new Array(100001).join('9');
  ['text', 'number', 'date', 'month', 'week', 'time', 'datetime-local', 'color', 'range', 'email', 'url'].forEach(function(t) {
    var i = el('input', {type: t, pattern: '(a|aa)+$', step: '0.' + new Array(2000).join('0') + '1', min: big, max: big}); i.value = big; i.value; i.validity.valid; i.validationMessage;
    try { i.stepUp(); } catch (e) {}
    i.valueAsNumber;
  });
  var d = el('input', {type: 'date'}); d.value = big + '-01-01'; assert_equals(d.value, '');
  var p = el('input', {pattern: '(a+)+$'}); p.value = 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!'; p.validity.patternMismatch;
  var q = el('input', {pattern: new Array(3000).join('(')}); q.value = 'x'; assert_false(q.validity.patternMismatch, 'an uncompilable pattern is ignored');
}, 'huge values and hostile attributes');

test(function() {
  var outer = el('fieldset', {disabled: ''}), cur = outer;
  for (var i = 0; i < 300; i++) { var n = el('fieldset'); cur.appendChild(n); cur = n; }
  var x = el('input', {required: ''}); cur.appendChild(x);
  assert_false(x.willValidate); outer.disabled = false; assert_true(x.willValidate);
  var f = el('form'); var g = f;
  for (var j = 0; j < 300; j++) { var h = el('form'); g.appendChild(h); g = h; }
  var y = el('input'); g.appendChild(y); assert_equals(y.form, g);
}, 'deeply nested fieldsets and forms');

test(function() {
  // Re-entrant script: listeners that mutate the tree while events are dispatched.
  var f = el('form'), a = el('input', {required: ''}), b = el('input', {required: ''}); f.append(a, b); ROOT.appendChild(f);
  a.addEventListener('invalid', function() { b.remove(); f.appendChild(el('input', {required: ''})); });
  f.checkValidity();
  f.reset();
  f.addEventListener('reset', function() { while (f.firstChild) f.removeChild(f.firstChild); });
  f.reset();
  assert_equals(f.length, 0);
  var s = el('select'); s.append(el('option'), el('option'));
  s.addEventListener('change', function() { s.length = 0; });
  var o = s.options.item(1); o.selected = true;
  f.remove();
}, 'listeners that mutate the form during events');

test(function() {
  // An invalid listener that empties the form during checkValidity() must not use freed controls.
  var f = el('form'); ROOT.appendChild(f);
  f.innerHTML = '<input required=""/><input required=""/><select required=""><option value=""></option></select><textarea required=""></textarea>';
  var fired = 0;
  f.firstChild.addEventListener('invalid', function() { fired++; f.textContent = ''; });
  assert_false(f.checkValidity());
  assert_equals(fired, 1);
  assert_equals(f.length, 0);
  f.remove();
}, 'checkValidity survives a listener that empties the form');

test(function() {
  var p = new Array(34).join('(') + '.' + new Array(34).join(')') + '*';
  var i = el('input', {pattern: p}); i.value = new Array(5001).join('x');
  i.validity.patternMismatch;
  var j = el('input', {pattern: '((((.))))*'}); j.value = new Array(40001).join('x');
  j.validity.patternMismatch;
  var k = el('input', {pattern: new Array(5000).join('(') + 'a' + new Array(5000).join(')')}); k.value = 'a';
  assert_false(k.validity.patternMismatch, 'a pattern nested too deeply is treated as uncompilable');
}, 'pattern matching with deep nesting and long values stays within the stack');
