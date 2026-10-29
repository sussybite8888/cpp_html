// Form owner association (HTML §4.10.18.3), form.elements, named properties, RadioNodeList and the form attributes.
// Plain HTML elements have no wrapper yet (html-elements-core) and the page's own tree is unreachable, so the tests use a
// fresh XHTML document whose root is a <legend> (a wrapped element that is not a form control).
var doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
var ROOT = doc.documentElement;
function el(tag, attrs) {
  var e = doc.createElement(tag);
  for (var k in (attrs || {})) e.setAttribute(k, attrs[k]);
  return e;
}

test(function() {
  var f = el('form'), i = el('input');
  assert_equals(i.form, null);
  f.appendChild(i); assert_equals(i.form, f);
  var div = el('legend'); f.appendChild(div);
  var b = el('button'); div.appendChild(b); assert_equals(b.form, f, 'any depth');
  i.remove(); assert_equals(i.form, null);
  var inner = el('form'), outer = el('form'), s = el('select');
  outer.appendChild(inner); inner.appendChild(s);
  assert_equals(s.form, inner, 'the nearest form ancestor');
  ['input', 'button', 'select', 'textarea', 'fieldset', 'output'].forEach(function(t) {
    var c = el(t); f.appendChild(c); assert_equals(c.form, f, t); c.remove(); assert_equals(c.form, null, t + ' removed');
  });
  var opt = el('option'), sel = el('select'); sel.appendChild(opt); f.appendChild(sel);
  assert_equals(opt.form, f, 'option.form is the select form owner');
  var og = el('optgroup'); sel.appendChild(og); var o2 = el('option'); og.appendChild(o2); assert_equals(o2.form, f);
  assert_equals(el('option').form, null);
  var fs = el('fieldset'), lg = el('legend'); fs.appendChild(lg); f.appendChild(fs); assert_equals(lg.form, f, 'legend.form is the fieldset form owner');
  assert_equals(el('legend').form, null);
  var lb = el('label', {}); var li = el('input'); lb.appendChild(li); f.appendChild(lb); assert_equals(lb.form, f, 'label.form is the labeled control form owner');
}, 'form owner from ancestors');

test(function() {
  var f = el('form', {id: 'f1'}), g = el('form', {id: 'g1'});
  var i = el('input', {form: 'f1'});
  ROOT.appendChild(f); ROOT.appendChild(g); ROOT.appendChild(i);
  assert_equals(i.form, f, 'the form attribute names a form in the tree');
  i.setAttribute('form', 'g1'); assert_equals(i.form, g);
  i.setAttribute('form', 'nope'); assert_equals(i.form, null);
  var inside = el('input', {form: 'f1'}); g.appendChild(inside);
  assert_equals(inside.form, f, 'the form attribute overrides the ancestor');
  inside.setAttribute('form', 'missing'); assert_equals(inside.form, g, 'a form attribute that matches no form falls back to the ancestor');
  var d = el('legend', {id: 'notaform'}); ROOT.appendChild(d); inside.setAttribute('form', 'notaform'); assert_equals(inside.form, g);
  inside.removeAttribute('form'); assert_equals(inside.form, g);
  i.setAttribute('form', 'f1');
  assert_equals(f.length, 1, 'a form= control outside the form belongs to its elements');
  assert_equals(f.elements.item(0), i); assert_equals(f.elements.namedItem('zz'), null);
  g.appendChild(el('input', {id: 'zz'})); assert_equals(g.elements.namedItem('zz') !== null, true);
  var detachedForm = el('form', {id: 'df'}), detachedInput = el('input', {form: 'df'});
  var holder = el('legend'); holder.append(detachedForm, detachedInput);
  assert_equals(detachedInput.form, null, 'the form attribute needs a connected element');
  [f, g, i, d].forEach(function(n) { n.remove(); });
}, 'form attribute');

test(function() {
  var f = el('form');
  var a = el('input', {name: 'a'}), b = el('button', {name: 'b'}), c = el('select', {name: 'c'}), d = el('textarea', {name: 'd'}),
      e = el('fieldset', {name: 'e'}), g = el('output', {name: 'g'}), img = el('input', {type: 'image', name: 'img'}), l = el('label'), lg = el('legend');
  var x = el('legend'); x.appendChild(a);
  f.append(x, b, c, d, e, g, img, l, lg);
  assert_equals(f.length, 6, 'input button select textarea fieldset output; not image inputs, label or legend');
  assert_equals(f.elements.length, 6);
  assert_equals(f.elements.item(0), a); assert_equals(f.elements.item(5), g); assert_equals(f.elements.item(6), null);
  assert_true(f.elements === f.elements, 'elements is [SameObject]');
  assert_true(f.elements instanceof HTMLFormControlsCollection);
  assert_true(f.elements instanceof HTMLCollection);
  var live = f.elements; f.appendChild(el('input')); assert_equals(live.length, 7, 'live');
  assert_equals(f.elements.namedItem('c'), c);
  assert_equals(f.elements.namedItem('img'), null, 'image buttons are not in elements');
  assert_equals(f.elements.namedItem('zzz'), null);
  assert_equals(f.elements.namedItem(''), null);
  ROOT.appendChild(f);
  assert_equals(f.length, 7, 'inserting the form keeps the collection right');
  assert_equals(f.elements.item(0), a);
  f.remove();
  assert_equals(f.elements.length, 7, 'removing the form keeps the collection right');
}, 'form.elements');

test(function() {
  var f = el('form');
  var a = el('input', {name: 'a', id: 'ida'}), b1 = el('input', {type: 'radio', name: 'r', value: 'x'}), b2 = el('input', {type: 'radio', name: 'r', value: 'y'}),
      b3 = el('input', {type: 'radio', name: 'r', value: 'z'}), img = el('img', {name: 'pic'});
  f.append(a, b1, b2, b3, img);
  assert_equals(f.a, a); assert_equals(f.ida, a, 'by id');
  assert_equals(f[0], a, 'indexed getter'); assert_equals(f[3], b3); assert_equals(f[4], undefined);
  var r = f.r;
  assert_true(r instanceof RadioNodeList); assert_equals(r.length, 3); assert_equals(r.item(1), b2);
  assert_equals(f.pic, img, 'img elements with a name are named properties');
  assert_equals(f.elements.r.length, 3); assert_true(f.elements.r instanceof RadioNodeList);
  assert_equals(f.elements.a, a);
  assert_equals(r.value, '');
  b2.checked = true; assert_equals(r.value, 'y');
  r.value = 'z'; assert_true(b3.checked); assert_false(b2.checked); assert_equals(r.value, 'z');
  r.value = 'nomatch'; assert_true(b3.checked, 'no match leaves the selection');
  var names = Object.getOwnPropertyNames(f).filter(function(n) { return isNaN(n); });
  assert_true(names.indexOf('a') >= 0 && names.indexOf('r') >= 0 && names.indexOf('pic') >= 0, 'supported property names: ' + names);
  a.name = 'renamed'; assert_equals(f.a, undefined); assert_equals(f.renamed, a);
  assert_true('renamed' in f);
  f.expando = 5; assert_equals(f.expando, 5);
  var single = el('form'); single.append(el('input', {name: 'only'})); assert_true(single.only instanceof HTMLInputElement, 'a single match is the element');
}, 'named properties and RadioNodeList');

test(function() {
  var f = el('form');
  assert_equals(f.action, '', 'an about:blank document gives the empty string (Chrome)'); assert_equals(f.method, 'get'); assert_equals(f.enctype, 'application/x-www-form-urlencoded');
  assert_equals(f.encoding, f.enctype); assert_equals(f.target, ''); assert_equals(f.name, ''); assert_equals(f.autocomplete, 'on');
  assert_equals(f.acceptCharset, ''); assert_false(f.noValidate); assert_equals(f.rel, '');
  f.method = 'POST'; assert_equals(f.method, 'post'); assert_equals(f.getAttribute('method'), 'POST');
  f.method = 'dialog'; assert_equals(f.method, 'dialog'); f.method = 'bogus'; assert_equals(f.method, 'get');
  f.enctype = 'Multipart/Form-Data'; assert_equals(f.enctype, 'multipart/form-data'); assert_equals(f.encoding, 'multipart/form-data');
  f.encoding = 'text/plain'; assert_equals(f.getAttribute('enctype'), 'text/plain');
  f.enctype = 'bogus'; assert_equals(f.enctype, 'application/x-www-form-urlencoded');
  f.autocomplete = 'OFF'; assert_equals(f.autocomplete, 'off'); f.autocomplete = 'zzz'; assert_equals(f.autocomplete, 'on');
  f.acceptCharset = 'utf-8 latin1'; assert_equals(f.getAttribute('accept-charset'), 'utf-8 latin1');
  f.noValidate = true; assert_true(f.hasAttribute('novalidate')); f.target = '_blank'; assert_equals(f.getAttribute('target'), '_blank');
  f.name = 'nm'; assert_equals(f.getAttribute('name'), 'nm');
  f.setAttribute('action', 'x/y'); assert_true(f.action.indexOf('x/y') >= 0);
  f.setAttribute('action', ''); assert_equals(f.action, '', 'an about:blank document gives the empty string (Chrome)');
  f.action = 'http://example.test/p?q#h'; assert_equals(f.action, 'http://example.test/p?q#h');
  f.rel = 'noopener'; assert_equals(f.getAttribute('rel'), 'noopener');
}, 'form attributes');

test(function() {
  var f = el('form');
  var t = el('input', {value: 'dflt'}), c = el('input', {type: 'checkbox', checked: ''}), s = el('select'), ta = el('textarea'), out = el('output'), r = el('input', {type: 'radio', name: 'q', value: '1', checked: ''}), r2 = el('input', {type: 'radio', name: 'q', value: '2'});
  var o1 = el('option', {value: '1'}), o2 = el('option', {value: '2', selected: ''}); s.append(o1, o2);
  ta.textContent = 'orig'; out.textContent = 'o0';
  f.append(t, c, s, ta, out, r, r2);
  t.value = 'changed'; c.checked = false; s.value = '1'; ta.value = 'edited'; out.value = 'changed out'; r2.checked = true;
  var resets = 0; f.addEventListener('reset', function(e) { resets++; assert_true(e.bubbles); assert_true(e.cancelable); });
  f.reset();
  assert_equals(resets, 1);
  assert_equals(t.value, 'dflt'); assert_true(c.checked); assert_equals(s.value, '2'); assert_equals(ta.value, 'orig'); assert_equals(out.value, 'o0');
  assert_true(r.checked); assert_false(r2.checked);
  t.value = 'again';
  f.addEventListener('reset', function(e) { e.preventDefault(); });
  f.reset(); assert_equals(t.value, 'again', 'a canceled reset event resets nothing');
}, 'form.reset()');

test(function() {
  // Indexed properties of the inherited getters (WebIDL §3.9): HTMLFormControlsCollection and RadioNodeList.
  var f = el('form');
  var a = el('input', {name: 'a'}), r1 = el('input', {type: 'radio', name: 'r', value: 'x'}), r2 = el('input', {type: 'radio', name: 'r', value: 'y'});
  f.append(a, r1, r2);
  var els = f.elements;
  assert_equals(els[0], a); assert_equals(els[2], r2); assert_equals(els[3], undefined);
  assert_true(0 in els); assert_true(2 in els); assert_false(3 in els);
  assert_equals(els.length, 3);
  assert_equals(Object.keys(els).join(), '0,1,2', 'named properties are not enumerable; indices are');
  assert_equals(Object.getOwnPropertyNames(els).filter(function(n) { return isNaN(n); }).sort().join(), 'a,r');
  assert_equals(els.r[0], r1); assert_equals(els.r[1], r2); assert_equals(els.r[2], undefined); assert_equals(Object.keys(els.r).join(), '0,1');
  var rn = f.r; assert_true(1 in rn); assert_equals(rn[1], r2);
  var d = Object.getOwnPropertyDescriptor(els, 0); assert_equals(d.value, a); assert_false(d.writable);
}, 'form.elements and RadioNodeList indexed access');
