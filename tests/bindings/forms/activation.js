// Activation behavior (HTML §4.10.5.1.x): checkbox, radio, buttons, labels; events and cancellation.
// Plain HTML elements have no wrapper yet (html-elements-core) and the page's own tree is unreachable, so the tests use a
// fresh XHTML document whose root is a <legend> (a wrapped element that is not a form control).
var doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
var ROOT = doc.documentElement;
function el(tag, attrs) {
  var e = doc.createElement(tag);
  for (var k in (attrs || {})) e.setAttribute(k, attrs[k]);
  return e;
}
function click(target) { return target.dispatchEvent(new MouseEvent('click', {bubbles: true, cancelable: true})); }
function log(target, types) {
  var out = [];
  types.forEach(function(t) { target.addEventListener(t, function(e) { out.push(t + ':' + (e.target.checked === undefined ? '' : e.target.checked)); }); });
  return out;
}

test(function() {
  var c = el('input', {type: 'checkbox'});
  ROOT.appendChild(c);
  var out = log(c, ['click', 'input', 'change']);
  click(c);
  assert_true(c.checked); assert_equals(out.join(), 'click:true,input:true,change:true', 'checkedness is changed before the click listeners run');
  click(c); assert_false(c.checked);
  c.indeterminate = true; click(c); assert_false(c.indeterminate, 'a click clears indeterminate');
  c.addEventListener('click', function(e) { e.preventDefault(); });
  c.checked = false; c.indeterminate = true; out.length = 0;
  click(c);
  assert_false(c.checked, 'canceled: legacy-canceled-activation restores checkedness'); assert_true(c.indeterminate, '...and indeterminate');
  assert_equals(out.join(), 'click:true', 'no input or change when canceled');
}, 'checkbox activation');

test(function() {
  var f = el('form'), a = el('input', {type: 'radio', name: 'g'}), b = el('input', {type: 'radio', name: 'g'}), c = el('input', {type: 'radio', name: 'g'});
  f.append(a, b, c); ROOT.appendChild(f);
  var changes = []; f.addEventListener('change', function(e) { changes.push(e.target === a ? 'a' : e.target === b ? 'b' : 'c'); });
  click(a); assert_true(a.checked);
  click(b); assert_true(b.checked); assert_false(a.checked);
  click(b); assert_true(b.checked);
  assert_equals(changes.join(), 'a,b', 'clicking a checked radio fires nothing');
  b.addEventListener('click', function(e) { e.preventDefault(); });
  click(c);
  assert_true(c.checked, 'c is checked');
  a.addEventListener('click', function(e) { e.preventDefault(); });
  click(a);
  assert_true(c.checked && !a.checked, 'a canceled click restores the previously checked radio');
  f.remove();
}, 'radio activation');

test(function() {
  var f = el('form'), a = el('input', {type: 'radio', name: 'g'}), b = el('input', {type: 'radio', name: 'g'});
  var other = el('form'), c = el('input', {type: 'radio', name: 'g'}), nameless = el('input', {type: 'radio'}), nameless2 = el('input', {type: 'radio'});
  f.append(a, b); other.append(c);
  a.checked = true; c.checked = true;
  assert_true(a.checked, 'a different form is a different group');
  b.checked = true; assert_false(a.checked); assert_true(c.checked);
  var holder = el('legend'); holder.append(nameless, nameless2); nameless.checked = true; nameless2.checked = true;
  assert_true(nameless.checked && nameless2.checked, 'radios without a name are their own group');
  var d1 = el('legend'), d2 = el('legend'), x = el('input', {type: 'radio', name: 'n'}), y = el('input', {type: 'radio', name: 'n'});
  d1.appendChild(x); d2.appendChild(y); x.checked = true; y.checked = true; assert_true(x.checked, 'detached trees are separate groups');
  var shared = el('legend'); shared.append(x, y); assert_true(y.checked); y.checked = true; assert_false(x.checked, 'same tree, no form: one group');
  var p = el('input', {type: 'radio', name: 'n', checked: ''}); shared.appendChild(p);
  assert_true(p.checked); assert_false(y.checked, 'inserting a checked radio unchecks the others in its group');
  p.name = 'other'; y.checked = true; assert_true(p.checked, 'changing the name changes the group');
  a.type = 'checkbox'; a.checked = true; b.checked = true; assert_true(a.checked, 'a checkbox is not in the group');
}, 'radio groups');

test(function() {
  var f = el('form'), t = el('input', {value: 'v'}), sub = el('input', {type: 'submit'}), rs = el('button', {type: 'reset'});
  f.append(t, sub, rs);
  var submits = [];
  f.addEventListener('submit', function(e) { submits.push(e.submitter === sub ? 'sub' : String(e.submitter)); e.preventDefault(); });
  ROOT.appendChild(f);
  click(sub);
  assert_equals(submits.join(), 'sub', 'a connected form fires submit with the submitter'); assert_true(submits.length === 1);
  t.value = 'changed'; click(rs); assert_equals(t.value, 'v', 'reset button resets');
  var d = el('input', {type: 'submit', disabled: ''}); f.appendChild(d); click(d); assert_equals(submits.length, 1, 'a disabled submit button does nothing');
  var bt = el('button'); f.appendChild(bt); click(bt); assert_equals(submits.length, 2, 'button defaults to type=submit');
  var nb = el('button', {type: 'button'}); f.appendChild(nb); click(nb); assert_equals(submits.length, 2);
  f.remove();
  var orphan = el('form'); var os = el('input', {type: 'submit'}); orphan.appendChild(os);
  orphan.addEventListener('submit', function() { submits.push('orphan'); });
  click(os); assert_equals(submits.length, 2, 'a disconnected form cannot navigate and fires no submit event');
}, 'submit and reset buttons');

test(function() {
  var f = el('form'), r = el('input', {required: '', name: 'r'}), sub = el('input', {type: 'submit'});
  f.append(r, sub); ROOT.appendChild(f);
  var submits = 0, invalids = 0;
  f.addEventListener('submit', function(e) { submits++; e.preventDefault(); });
  r.addEventListener('invalid', function() { invalids++; });
  click(sub);
  assert_equals(submits, 0); assert_equals(invalids, 1, 'interactive validation blocks submission and fires invalid');
  f.noValidate = true; click(sub); assert_equals(submits, 1);
  f.noValidate = false; sub.formNoValidate = true; click(sub); assert_equals(submits, 2);
  sub.formNoValidate = false; r.value = 'x'; click(sub); assert_equals(submits, 3);
  r.value = '';
  r.addEventListener('invalid', function(e) { e.preventDefault(); });
  click(sub); assert_equals(submits, 3); assert_equals(invalids, 2);
  f.remove();
}, 'interactive validation on submit');

test(function() {
  var f = el('form', {action: 'javascript:0'}), sub = el('input', {type: 'submit'});
  f.appendChild(sub); ROOT.appendChild(f);
  var count = 0; f.addEventListener('submit', function() { count++; });
  f.submit();
  assert_equals(count, 0, 'form.submit() fires no submit event');
  f.remove();
}, 'form.submit()');

test(function() {
  var c = el('input', {type: 'checkbox', id: 'cb1'}), l = el('label', {'for': 'cb1'}), wrap = el('label'), inner = el('input', {type: 'checkbox'}), span = el('legend');
  ROOT.append(c, l); wrap.append(span, inner); ROOT.appendChild(wrap);
  var inputs = 0; c.addEventListener('input', function() { inputs++; });
  click(l); assert_true(c.checked); assert_equals(inputs, 1, 'a click on the label activates the labeled control');
  click(span); assert_true(inner.checked, 'a click inside a wrapping label activates its first labelable descendant');
  click(inner); assert_false(inner.checked, 'a click on the control itself is not doubled');
  var btn = el('button'); l.appendChild(btn);
  c.checked = false; click(btn); assert_false(c.checked, 'a click on interactive content inside the label does not activate the control');
  c.disabled = true; click(l); assert_false(c.checked, 'a disabled control is not activated');
  [c, l, wrap].forEach(function(n) { n.remove(); });
}, 'label activation');

test(function() {
  var c = el('input', {type: 'checkbox', id: 'lbl1'}), l1 = el('label', {'for': 'lbl1'}), l2 = el('label'), l3 = el('label', {'for': 'other'});
  l2.appendChild(c);
  ROOT.append(l1, l2, l3);
  assert_true(c.labels instanceof NodeList); assert_equals(c.labels.length, 2); assert_equals(c.labels[0], l1); assert_equals(c.labels.item(1), l2);
  var live = c.labels; l3.setAttribute('for', 'lbl1'); assert_equals(live.length, 3, 'live: l3 now labels c too');
  assert_equals(live.item(2), l3);
  l3.setAttribute('for', 'other'); assert_equals(live.length, 2);
  assert_equals(el('input', {type: 'hidden'}).labels, null);
  assert_equals(el('select').labels.length, 0); assert_equals(el('button').labels.length, 0); assert_equals(el('textarea').labels.length, 0);
  assert_equals(el('output').labels.length, 0); assert_equals(el('progress').labels.length, 0); assert_equals(el('meter').labels.length, 0);
  [l1, l2, l3].forEach(function(n) { n.remove(); });
}, 'labels');
