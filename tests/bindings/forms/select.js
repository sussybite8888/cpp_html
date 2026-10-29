// HTMLSelectElement, HTMLOptionElement, HTMLOptGroupElement, HTMLDataListElement: the list of options, the selectedness
// setting algorithm, options.length / indexed setter, selectedOptions, Option(), customizable select (HTML §4.10.7-§4.10.11).
var doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
var ROOT = doc.documentElement;
function el(tag, attrs) {
  var e = doc.createElement(tag);
  for (var k in (attrs || {})) e.setAttribute(k, attrs[k]);
  return e;
}
function select(values, attrs, selected) {
  var s = el('select', attrs);
  values.forEach(function(v, i) { var o = el('option', {value: v}); o.textContent = 'opt' + v; if (selected && selected.indexOf(i) >= 0) o.setAttribute('selected', ''); s.appendChild(o); });
  return s;
}
function opts(s) { var r = []; for (var i = 0; i < s.options.length; i++) r.push(s.options[i]); return r; }
function sel(s) { return opts(s).map(function(o, i) { return o.selected ? i : null; }).filter(function(x) { return x !== null; }).join(); }

test(function() {
  var s = el('select');
  assert_true(s instanceof HTMLSelectElement); assert_equals(s.type, 'select-one'); assert_equals(s.length, 0); assert_equals(s.selectedIndex, -1);
  assert_equals(s.value, ''); assert_equals(s.options.length, 0); assert_true(s.options instanceof HTMLOptionsCollection); assert_true(s.options === s.options);
  s.multiple = true; assert_equals(s.type, 'select-multiple'); s.multiple = false;
  assert_equals(s.size, 0); s.size = 5; assert_equals(s.getAttribute('size'), '5');
  s.name = 'n'; s.required = true; s.disabled = true; s.autocomplete = 'off';
  ['name', 'required', 'disabled', 'autocomplete'].forEach(function(a) { assert_true(s.hasAttribute(a), a); });
}, 'select basics');

test(function() {
  var a = select(['a', 'b', 'c']);
  assert_equals(a.selectedIndex, 0, 'a single select with no selected option selects the first one'); assert_equals(a.value, 'a');
  var b = select(['a', 'b', 'c'], {}, [1]); assert_equals(b.selectedIndex, 1); assert_equals(b.value, 'b');
  var c = select(['a', 'b', 'c'], {}, [0, 2]); assert_equals(sel(c), '2', 'two selected: only the last stays selected');
  var d = select(['a', 'b', 'c'], {multiple: ''}); assert_equals(d.selectedIndex, -1); assert_equals(sel(d), '');
  var e = select(['a', 'b', 'c'], {multiple: ''}, [0, 2]); assert_equals(sel(e), '0,2'); assert_equals(e.selectedIndex, 0);
  var f = select(['a', 'b', 'c'], {size: '3'}); assert_equals(f.selectedIndex, -1, 'a listbox select has no forced selection');
  var g = select(['a', 'b'], {size: '1'}); assert_equals(g.selectedIndex, 0);
  var h = select(['a', 'b']); h.options.item(0).disabled = true; h.appendChild(el('option', {value: 'z'}));
  assert_equals(h.selectedIndex, 0, 'already selected stays even when disabled');
  var disabledFirst = el('select'); disabledFirst.appendChild(el('option', {disabled: ''})); disabledFirst.appendChild(el('option', {value: 'y'}));
  assert_equals(disabledFirst.selectedIndex, 1, 'the first non-disabled option is selected');
}, 'selectedness setting algorithm');

test(function() {
  var s = select(['a', 'b', 'c']);
  s.selectedIndex = 2; assert_equals(s.value, 'c'); assert_equals(sel(s), '2');
  s.selectedIndex = -1; assert_equals(s.selectedIndex, -1, 'selectedIndex = -1 deselects everything'); assert_equals(s.value, '');
  s.selectedIndex = 7; assert_equals(s.selectedIndex, -1, 'out of range deselects'); 
  s.value = 'b'; assert_equals(s.selectedIndex, 1);
  s.value = 'nomatch'; assert_equals(s.selectedIndex, -1, 'no option has the value: nothing selected');
  var m = select(['a', 'b', 'c'], {multiple: ''}); m.selectedIndex = 1; assert_equals(sel(m), '1');
  m.options.item(2).selected = true; assert_equals(sel(m), '1,2', 'multiple allows several');
  m.options.item(1).selected = false; assert_equals(sel(m), '2');
  assert_equals(m.selectedOptions.length, 1); assert_equals(m.selectedOptions.item(0), m.options.item(2)); assert_true(m.selectedOptions === m.selectedOptions);
  m.options.item(0).selected = true; assert_equals(m.selectedOptions.length, 2, 'selectedOptions is live');
  var o = select(['a', 'b']); o.options.item(1).selected = true; assert_false(o.options.item(0).selected, 'selecting one deselects the other');
  o.options.item(1).selected = false; assert_equals(o.selectedIndex, 0, 'deselecting the only selected option of a dropdown reselects the first');
}, 'selectedIndex, value, option.selected');

test(function() {
  var s = select(['a', 'b']);
  var o = s.options.item(0);
  assert_true(o instanceof HTMLOptionElement); assert_equals(o.index, 0); assert_equals(s.options.item(1).index, 1);
  assert_equals(o.value, 'a'); o.removeAttribute('value'); assert_equals(o.value, 'opta', 'value falls back to the text');
  o.textContent = '  hello   \n world '; assert_equals(o.text, 'hello world'); assert_equals(o.label, 'hello world');
  o.label = 'L'; assert_equals(o.label, 'L'); assert_equals(o.getAttribute('label'), 'L'); o.text = 'T'; assert_equals(o.textContent, 'T');
  o.value = 'v'; assert_equals(o.getAttribute('value'), 'v');
  assert_false(o.defaultSelected); o.defaultSelected = true; assert_true(o.hasAttribute('selected')); assert_true(o.selected);
  assert_equals(el('option').index, 0);
  o.disabled = true; assert_true(o.hasAttribute('disabled'));
  var sc = el('option'); sc.append('a ', doc.createElement('legend'), ' b'); assert_equals(sc.text, 'a b');
}, 'option attributes');

test(function() {
  var o = new Option();
  assert_true(o instanceof HTMLOptionElement); assert_equals(o.text, ''); assert_false(o.selected); assert_false(o.defaultSelected); assert_false(o.hasAttribute('value'));
  var p = new Option('text', 'val', true, true);
  assert_equals(p.text, 'text'); assert_equals(p.value, 'val'); assert_true(p.defaultSelected); assert_true(p.selected); assert_equals(p.getAttribute('value'), 'val');
  var q = new Option('t', undefined, false, true); assert_false(q.hasAttribute('value')); assert_true(q.selected); assert_false(q.defaultSelected);
  assert_equals(Option.length, 0); assert_equals(Option.name, 'Option');
}, 'Option() factory');

test(function() {
  var s = select(['a', 'b', 'c']);
  s.length = 5; assert_equals(s.options.length, 5); assert_equals(s.options.item(4).value, '');
  s.length = 2; assert_equals(s.options.length, 2); assert_equals(s.options.item(1).value, 'b');
  s.length = 0; assert_equals(s.selectedIndex, -1);
  var t = select(['a', 'b', 'c']);
  t.remove(1); assert_equals(opts(t).map(function(o) { return o.value; }).join(), 'a,c');
  t.remove(9); assert_equals(t.options.length, 2); t.remove(-1); assert_equals(t.options.length, 2);
  t.options.remove(0); assert_equals(t.options.length, 1);
  var u = select(['a', 'b']);
  assert_equals(u[0].value, 'a'); assert_equals(u[1].value, 'b'); assert_equals(u[2], undefined); assert_equals(u.item(1).value, 'b'); assert_equals(u.item(5), null);
  assert_equals(u.namedItem('x'), null); u.options.item(1).id = 'second'; assert_equals(u.namedItem('second'), u.options.item(1));
  u[3] = new Option('n', 'N');
  assert_equals(u.length, 4, 'indexed setter pads with blank options'); assert_equals(u[3].value, 'N'); assert_equals(u[2].value, '');
  u[0] = new Option('r', 'R'); assert_equals(u[0].value, 'R'); assert_equals(u.length, 4, 'replaces');
  u[1] = null; assert_equals(u.length, 3, 'null removes');
  u.options.length = 1; assert_equals(u.length, 1);
  u.options.selectedIndex = 0; assert_equals(u.options.selectedIndex, 0);
}, 'length, remove(), indexed access');

test(function() {
  var s = el('select'), g = el('optgroup', {label: 'G'}), o1 = el('option', {value: '1'}), o2 = el('option', {value: '2'}), o3 = el('option', {value: '3'});
  g.appendChild(o2); s.append(o1, g, o3);
  assert_equals(s.options.length, 3); assert_equals(s.options.item(1), o2, 'options inside optgroups count, in tree order');
  assert_equals(o2.index, 1); assert_equals(o3.index, 2);
  assert_true(g instanceof HTMLOptGroupElement); assert_equals(g.label, 'G'); g.disabled = true; assert_true(g.hasAttribute('disabled'));
  assert_equals(o2.form, null);
  var nested = el('select'); nested.append(el('option', {value: 'in'})); 
  var outer = el('select'); outer.append(el('option', {value: 'out'}));
  assert_equals(nested.options.length, 1);
  var dl = el('datalist'), x = el('option', {value: 'x'}), y = el('option', {value: 'y'});
  dl.append(x, y); assert_true(dl.options instanceof HTMLCollection); assert_equals(dl.options.length, 2); assert_equals(dl.options.item(1), y);
  assert_equals(x.index, 0); assert_equals(y.index, 1); assert_true(dl.options === dl.options);
}, 'optgroup and datalist');

test(function() {
  var f = el('form'), s = select(['a', 'b', 'c'], {multiple: ''}, [0, 2]);
  f.appendChild(s);
  s.options.item(0).selected = false; s.options.item(2).selected = false; s.options.item(1).selected = true;
  f.reset(); assert_equals(sel(s), '0,2', 'reset restores the selected attributes');
  var d = select(['a', 'b', 'c']); f.appendChild(d); d.value = 'c'; f.reset(); assert_equals(d.value, 'a');
}, 'select reset');

test(function() {
  // Customizable select: the first <selectedcontent> shows a clone of the selected option's content.
  var s = el('select'), sc = el('selectedcontent'), o1 = el('option', {value: '1'}), o2 = el('option', {value: '2'});
  o1.textContent = 'One'; o2.textContent = 'Two';
  s.append(sc, o1, o2);
  assert_true(sc instanceof HTMLSelectedContentElement);
  assert_equals(sc.textContent, 'One', 'the selected option is cloned in');
  s.value = '2'; assert_equals(sc.textContent, 'Two');
  o2.textContent = 'Deux'; assert_equals(sc.textContent, 'Deux', 'follows the option content');
  s.selectedIndex = -1; assert_equals(sc.textContent, '');
}, 'selectedcontent');

test(function() {
  var s = select(['a', 'b'], {required: ''});
  assert_false(s.validity.valueMissing, 'the first option is selected and has a value');
  var p = el('select', {required: ''}); p.append(el('option', {value: ''}), el('option', {value: 'x'}));
  assert_true(p.validity.valueMissing, 'a selected placeholder label option is missing');
  p.value = 'x'; assert_false(p.validity.valueMissing);
  assert_equals(p.validationMessage, '');
  p.selectedIndex = 0; assert_equals(p.validationMessage, 'Please select an item in the list.');
  var m = select(['a'], {required: '', multiple: ''}); assert_true(m.validity.valueMissing);
  var lb = el('select', {required: '', size: '3'}); lb.append(el('option', {value: 'x'})); assert_true(lb.validity.valueMissing, 'a listbox with nothing selected is missing');
  lb.options.item(0).selected = true; assert_false(lb.validity.valueMissing);
}, 'select validity');

test(function() {
  // The indexed getter is inherited from HTMLCollection; the indexed setter is HTMLOptionsCollection's own.
  var s = select(['a', 'b', 'c']);
  var o = s.options;
  assert_equals(o[0], o.item(0)); assert_equals(o[2].value, 'c'); assert_equals(o[3], undefined);
  assert_true(1 in o); assert_false(3 in o);
  assert_equals(Object.keys(o).join(), '0,1,2');
  var n = new Option('N', 'n');
  o[3] = n; assert_equals(s.length, 4); assert_equals(o[3], n); assert_equals(n.parentNode, s, 'appended at length');
  var m = new Option('M', 'm');
  o[0] = m; assert_equals(s.length, 4); assert_equals(o[0], m, 'replaces the option at the index'); assert_equals(m.parentNode, s);
  o[0] = null; assert_equals(s.length, 3, 'null removes the option'); assert_equals(o[0].value, 'b');
  o[6] = new Option('P', 'p'); assert_equals(s.length, 7, 'a setter beyond the length pads with blank options'); assert_equals(o[6].value, 'p'); assert_equals(o[5].value, '');
  o[9] = null; assert_equals(s.length, 7, 'null beyond the length removes nothing');
  var d = Object.getOwnPropertyDescriptor(o, 0); assert_true(d.writable); assert_true(d.enumerable);
}, 'options indexed access, indexed setter and null removal');
