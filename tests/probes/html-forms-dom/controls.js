// html-forms-dom: select/option/textarea/selection/output/progress/meter/form/label/fieldset/activation behaviors, as one line per case.
// Captured with: node tools/chrome/chrome_ref.mjs --probe tests/probes/html-forms-dom/controls.js --out tests/probes/html-forms-dom/controls.chrome.json
const doc = document.implementation.createDocument('http://www.w3.org/1999/xhtml', 'legend');
const root = doc.documentElement;
const el = (tag, attrs = {}, text) => {
  const e = doc.createElement(tag);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  if (text !== undefined) e.textContent = text;
  return e;
};
const out = {};
const J = (v) => JSON.stringify(v);
const opts = (s) => Array.from({ length: s.options.length }, (_, i) => s.options.item(i));
const sel = (s) => 'idx=' + s.selectedIndex + ' val=' + J(s.value) + ' sel=[' + opts(s).map((o, i) => (o.selected ? i : '')).filter((x) => x !== '').join(',') + '] n=' + s.length;
const mk = (values, attrs = {}, selected = []) => {
  const s = el('select', attrs);
  values.forEach((v, i) => { const o = el('option', { value: v }, 'T' + v); if (selected.includes(i)) o.setAttribute('selected', ''); s.appendChild(o); });
  return s;
};
const rows = [];
const add = (label, fn) => { let r; try { r = fn(); } catch (e) { r = 'throws ' + e.name; } rows.push(label + ' => ' + r); };

// select
for (const [label, attrs, selected] of [['single', {}, []], ['single sel1', {}, [1]], ['single sel0,2', {}, [0, 2]], ['multiple', { multiple: '' }, []], ['multiple sel0,2', { multiple: '' }, [0, 2]],
  ['size3', { size: '3' }, []], ['size1', { size: '1' }, []], ['size3 sel1', { size: '3' }, [1]], ['multiple size1', { multiple: '', size: '1' }, []]])
  add('select ' + label, () => sel(mk(['a', 'b', 'c'], attrs, selected)));
add('select disabled first', () => { const s = el('select'); s.append(el('option', { disabled: '' }), el('option', { value: 'y' })); return sel(s); });
add('select all disabled', () => { const s = el('select'); s.append(el('option', { disabled: '' }), el('option', { disabled: '' })); return sel(s); });
add('select selectedIndex=2', () => { const s = mk(['a', 'b', 'c']); s.selectedIndex = 2; return sel(s); });
add('select selectedIndex=-1', () => { const s = mk(['a', 'b', 'c']); s.selectedIndex = -1; return sel(s); });
add('select selectedIndex=9', () => { const s = mk(['a', 'b', 'c']); s.selectedIndex = 9; return sel(s); });
add('select value=b', () => { const s = mk(['a', 'b', 'c']); s.value = 'b'; return sel(s); });
add('select value=zz', () => { const s = mk(['a', 'b', 'c']); s.value = 'zz'; return sel(s); });
add('select multiple value=b', () => { const s = mk(['a', 'b', 'c'], { multiple: '' }, [0, 2]); s.value = 'b'; return sel(s); });
add('select option2.selected=true', () => { const s = mk(['a', 'b', 'c']); s.options.item(2).selected = true; return sel(s); });
add('select option0.selected=false', () => { const s = mk(['a', 'b', 'c']); s.options.item(0).selected = false; return sel(s); });
add('select multiple option.selected', () => { const s = mk(['a', 'b', 'c'], { multiple: '' }); s.options.item(0).selected = true; s.options.item(2).selected = true; s.options.item(0).selected = false; return sel(s); });
add('select remove selected', () => { const s = mk(['a', 'b', 'c'], {}, [1]); s.remove(1); return sel(s); });
add('select length=1', () => { const s = mk(['a', 'b', 'c'], {}, [2]); s.length = 1; return sel(s); });
add('select length=5', () => { const s = mk(['a', 'b', 'c']); s.length = 5; return sel(s) + ' last=' + J(s.options.item(4).value); });
add('select add option with selected', () => { const s = mk(['a', 'b']); s.appendChild(el('option', { value: 'c', selected: '' })); return sel(s); });
add('select multiple->single', () => { const s = mk(['a', 'b', 'c'], { multiple: '' }, [0, 2]); s.removeAttribute('multiple'); return sel(s); });
add('select single->multiple', () => { const s = mk(['a', 'b', 'c']); s.multiple = true; return sel(s); });
add('select optgroup', () => { const s = el('select'); const g = el('optgroup'); g.append(el('option', { value: 'x' })); s.append(el('option', { value: 'a' }), g); return sel(s) + ' idx=' + s.options.item(1).index; });
add('select indexed set', () => { const s = mk(['a', 'b']); s[3] = new Option('t', 'v'); return sel(s) + ' vals=' + opts(s).map((o) => o.value).join('|'); });
add('select indexed null', () => { const s = mk(['a', 'b']); s[0] = null; return sel(s); });
add('select selectedOptions', () => { const s = mk(['a', 'b', 'c'], { multiple: '' }, [0, 2]); return s.selectedOptions.length + ' ' + s.selectedOptions.item(1).value; });
add('select type', () => mk(['a']).type + ' ' + mk(['a'], { multiple: '' }).type);
add('select size attr', () => { const s = el('select'); const r = [s.size]; s.setAttribute('size', '-1'); r.push(s.size); s.setAttribute('size', 'x'); r.push(s.size); s.size = 3; r.push(s.getAttribute('size')); return r.join(','); });
out.select = rows.splice(0).join('\n');

// option
add('option text collapse', () => { const o = el('option', {}, '  a \n  b\t c '); return J(o.text) + ' ' + J(o.label) + ' ' + J(o.value); });
add('option label attr', () => { const o = el('option', { label: 'L', value: 'V' }, 'T'); return J(o.label) + J(o.value); });
add('option empty label', () => { const o = el('option', { label: '' }, 'T'); return J(o.label); });
add('option empty value', () => { const o = el('option', { value: '' }, 'T'); return J(o.value); });
add('option text setter', () => { const o = el('option'); o.text = ' x  y '; return J(o.textContent) + J(o.text); });
add('option script text', () => { const o = el('option'); o.append('a ', el('legend', {}, 'zz'), ' b'); return J(o.text); });
add('option Option()', () => { const o = new Option('t', 'v', true, true); return [o.text, o.value, o.defaultSelected, o.selected, o.getAttribute('value'), o.index, o.form].join('|'); });
add('option Option() novalue', () => { const o = new Option('t'); return [o.value, o.hasAttribute('value'), o.defaultSelected, o.selected].join('|'); });
add('option Option() sel only', () => { const o = new Option('t', 'v', false, true); const s = el('select'); s.append(new Option('a', 'a'), o); return [o.selected, o.defaultSelected, sel(s)].join('|'); });
add('option defaultSelected', () => { const s = mk(['a', 'b']); const o = s.options.item(1); o.defaultSelected = true; return sel(s) + ' ' + o.selected; });
add('option selected attr after dirty', () => { const s = mk(['a', 'b']); const o = s.options.item(1); o.selected = false; o.setAttribute('selected', ''); return sel(s) + ' ' + o.selected; });
add('option index detached', () => el('option').index);
add('option form', () => { const f = el('form'); const s = mk(['a']); f.appendChild(s); return s.options.item(0).form === f; });
out.option = rows.splice(0).join('\n');

// textarea
add('textarea default', () => { const t = el('textarea'); return [t.value, t.defaultValue, t.textLength, t.cols, t.rows, t.type, t.wrap, t.selectionStart, t.selectionEnd, t.selectionDirection].map(J).join(' '); });
add('textarea text', () => { const t = el('textarea', {}, 'a\r\nb\rc\nd'); return J(t.defaultValue) + J(t.value) + t.textLength; });
add('textarea value set', () => { const t = el('textarea', {}, 'x'); t.value = 'a\r\nb'; return J(t.value) + t.textLength + ' sel=' + t.selectionStart + ',' + t.selectionEnd + ' dv=' + J(t.defaultValue); });
add('textarea dirty default', () => { const t = el('textarea', {}, 'x'); t.value = 'y'; t.defaultValue = 'z'; return J(t.value) + J(t.textContent); });
add('textarea clean default', () => { const t = el('textarea', {}, 'x'); t.defaultValue = 'z'; return J(t.value); });
add('textarea children', () => { const t = el('textarea'); t.append('a', el('legend', {}, 'ignored'), 'b'); return J(t.defaultValue) + J(t.value); });
add('textarea cols rows', () => { const t = el('textarea'); const r = []; for (const v of ['0', '-1', 'x', '5', '5.7', '2147483648']) { t.setAttribute('cols', v); t.setAttribute('rows', v); r.push(t.cols + '/' + t.rows); } return r.join(' '); });
add('textarea cols set 0', () => { const t = el('textarea'); try { t.cols = 0; } catch (e) { return e.name; } return 'ok'; });
add('textarea selection', () => { const t = el('textarea', {}, 'hello world'); t.value = 'hello world'; t.setSelectionRange(2, 5, 'backward'); const r = [t.selectionStart, t.selectionEnd, t.selectionDirection]; t.setSelectionRange(9, 2); r.push(t.selectionStart, t.selectionEnd, t.selectionDirection); t.select(); r.push(t.selectionStart, t.selectionEnd); t.selectionStart = 4; r.push(t.selectionStart, t.selectionEnd); t.selectionEnd = 2; r.push(t.selectionStart, t.selectionEnd); return r.join(','); });
for (const [mode, rs, a, b] of [['preserve', 'XY', 0, 5], ['select', 'XY', 2, 4], ['start', 'XY', 2, 4], ['end', 'XY', 2, 4], ['preserve', 'LONGER', 1, 2], ['preserve', '', 0, 3], ['select', 'Z', 7, 7], ['preserve', 'Q', 20, 30]])
  add('textarea setRangeText ' + mode + ' ' + rs + ' ' + a + '-' + b, () => { const t = el('textarea'); t.value = 'hello world'; t.setSelectionRange(3, 8); t.setRangeText(rs, a, b, mode); return J(t.value) + ' ' + t.selectionStart + ',' + t.selectionEnd; });
add('textarea setRangeText bad', () => { const t = el('textarea'); t.value = 'abc'; t.setRangeText('x', 3, 1); return 'no throw'; });
add('textarea setRangeText 1arg', () => { const t = el('textarea'); t.value = 'abcdef'; t.setSelectionRange(1, 3); t.setRangeText('ZZ'); return J(t.value) + t.selectionStart + ',' + t.selectionEnd; });
add('textarea validity', () => { const t = el('textarea', { required: '' }); const r = [t.validity.valueMissing, t.validationMessage]; t.value = 'x'; r.push(t.validity.valid); t.readOnly = true; t.value = ''; r.push(t.validity.valid, t.willValidate); return r.join('|'); });
out.textarea = rows.splice(0).join('\n');

// input selection api
for (const t of ['text', 'search', 'tel', 'url', 'password', 'email', 'number', 'date', 'range', 'checkbox'])
  add('input selection ' + t, () => {
    const i = el('input', { type: t }); const r = [i.selectionStart, i.selectionEnd, i.selectionDirection];
    try { i.setSelectionRange(0, 0); r.push('set ok'); } catch (e) { r.push(e.name); }
    try { i.setRangeText('x'); r.push('rt ok'); } catch (e) { r.push(e.name); }
    try { i.selectionStart = 1; r.push('ss ok'); } catch (e) { r.push(e.name); }
    return r.map(J).join(' ');
  });
add('input selection flow', () => { const i = el('input', { value: 'hello world' }); const r = [i.selectionStart, i.selectionEnd]; i.value = 'hello world'; r.push(i.selectionStart); i.value = 'hi'; r.push(i.selectionStart, i.selectionEnd); i.setSelectionRange(0, 1, 'forward'); r.push(i.selectionDirection); i.setRangeText('YO', 0, 1, 'select'); r.push(i.value, i.selectionStart, i.selectionEnd); return r.join(','); });
add('input selection type switch', () => { const i = el('input', { value: 'abcdef' }); i.value = 'abcdef'; i.setSelectionRange(1, 3); i.type = 'email'; const r = [i.selectionStart]; i.type = 'text'; r.push(i.selectionStart, i.selectionEnd); return r.join(','); });
add('input select()', () => { const i = el('input'); i.value = 'abc'; i.select(); return i.selectionStart + ',' + i.selectionEnd + ',' + i.selectionDirection; });
out.inputSelection = rows.splice(0).join('\n');

// output, progress, meter
add('output', () => { const o = el('output', {}, 'init'); const r = [o.value, o.defaultValue, o.type]; o.value = 'v'; r.push(o.value, o.defaultValue, o.textContent); o.defaultValue = 'd2'; r.push(o.value, o.defaultValue); return r.map(J).join(' '); });
add('output defaultValue', () => { const o = el('output'); o.defaultValue = 'd'; return J(o.value) + J(o.textContent); });
for (const [attrs, label] of [[{}, 'none'], [{ value: '0.5' }, 'v.5'], [{ value: '2', max: '4' }, 'v2m4'], [{ value: '9', max: '4' }, 'v9m4'], [{ value: '-1' }, 'v-1'], [{ value: 'x' }, 'vx'], [{ max: '0' }, 'm0'], [{ max: '-2', value: '1' }, 'm-2'], [{ value: '1e1', max: '1e2' }, 'exp'], [{ value: ' 1' }, 'vsp']])
  add('progress ' + label, () => { const p = el('progress', attrs); return [p.value, p.max, p.position].join(','); });
add('progress set', () => { const p = el('progress'); const r = []; p.value = 0.25; r.push(p.getAttribute('value')); p.value = -3; r.push(p.getAttribute('value')); for (const v of [0, -1]) { try { p.max = v; r.push(p.getAttribute('max')); } catch (e) { r.push(e.name); } } try { p.value = Infinity; } catch (e) { r.push(e.name); } return r.join(','); });
for (const [attrs, label] of [[{}, 'none'], [{ value: '0.5' }, 'v.5'], [{ min: '10', max: '20' }, 'm10-20'], [{ min: '10', max: '20', value: '25' }, 'over'], [{ min: '5', max: '2' }, 'min>max'], [{ low: '0.3', high: '0.7', optimum: '0.9', value: '0.5' }, 'lho'],
  [{ low: '0.8', high: '0.2' }, 'low>high'], [{ optimum: '5' }, 'opt5'], [{ min: 'x', max: 'y', value: 'z' }, 'junk'], [{ low: '-1', high: '9' }, 'lh out']])
  add('meter ' + label, () => { const m = el('meter', attrs); return [m.value, m.min, m.max, m.low, m.high, m.optimum].join(','); });
out.gauges = rows.splice(0).join('\n');

// form, names, labels, fieldset, buttons
add('form basics', () => { const f = el('form'); return [f.action === doc.URL, f.method, f.enctype, f.encoding, f.target, f.autocomplete, f.length, f.acceptCharset, f.noValidate].map(J).join(' '); });
add('form method enum', () => { const f = el('form'); const r = []; for (const v of ['GET', 'Post', 'dialog', 'x', '', 'DIALOG ']) { f.setAttribute('method', v); r.push(f.method); } return r.join(','); });
add('form enctype enum', () => { const f = el('form'); const r = []; for (const v of ['multipart/form-data', 'TEXT/PLAIN', 'x', 'application/x-www-form-urlencoded']) { f.setAttribute('enctype', v); r.push(f.enctype); } return r.join(','); });
add('form elements', () => { const f = el('form'); f.append(el('input', { name: 'a' }), el('input', { type: 'image', name: 'i' }), el('button', { name: 'b' }), el('select', { name: 'c' }), el('textarea', { name: 'd' }), el('fieldset', { name: 'e' }), el('output', { name: 'f' }), el('label'), el('legend'), el('object', { name: 'o' }), el('img', { name: 'im' }), el('progress'), el('meter'), el('datalist'));
  return f.length + ' ' + f.elements.length + ' ' + Array.from({ length: f.length }, (_, i) => f.elements.item(i).localName).join(',') + ' ' + ['a', 'i', 'o', 'im', 'zz'].map((n) => (f[n] ? f[n].localName : f[n])).join(','); });
add('form radio list', () => { const f = el('form'); f.append(el('input', { type: 'radio', name: 'r', value: '1' }), el('input', { type: 'radio', name: 'r', value: '2', checked: '' }), el('input', { name: 'r', type: 'text' })); const r = f.r; return [r.constructor.name, r.length, r.value, f.elements.r.constructor.name].join(','); });
add('form named by id and name', () => { const f = el('form'); const a = el('input', { id: 'x', name: 'y' }); f.append(a); return [f.x === a, f.y === a, f.elements.namedItem('x') === a, f.elements.namedItem('y') === a].join(','); });
add('form named dup', () => { const f = el('form'); f.append(el('input', { name: 'x' }), el('input', { name: 'x' })); return [f.x.constructor.name, f.x.length, f.elements.namedItem('x').constructor.name].join(','); });
add('form owner form attr', () => { const g = el('form', { id: 'g1' }); const i = el('input', { form: 'g1' }); root.append(g, i); const r = [i.form === g, g.length]; i.setAttribute('form', 'nope'); r.push(i.form === null); g.remove(); i.remove(); return r.join(','); });
add('form owner nested', () => { const outer = el('form'), inner = el('form'), i = el('input'); outer.append(inner); inner.append(i); return [i.form === inner, outer.length, inner.length].join(','); });
add('labels', () => { const c = el('input', { id: 'c1', type: 'checkbox' }), l1 = el('label', { for: 'c1' }), l2 = el('label'); l2.append(c); root.append(l1, l2); const r = [c.labels.length, c.labels.item(0) === l1, c.labels.item(1) === l2]; l1.remove(); l2.remove(); return r.join(','); });
add('labels hidden', () => { const i = el('input', { type: 'hidden' }); return String(i.labels); });
add('fieldset legend', () => { const fs = el('fieldset'), l1 = el('legend'), l2 = el('legend'), a = el('input', { required: '' }), b = el('input', { required: '' }), c = el('input', { required: '' }); l1.append(a); l2.append(b); fs.append(l2, l1, c); fs.disabled = true; return [a.willValidate, b.willValidate, c.willValidate].join(','); });
add('fieldset elements', () => { const fs = el('fieldset'); const d = el('legend'); d.append(el('input'), el('button'), el('select')); fs.append(d, el('textarea'), el('output'), el('object'), el('label')); return fs.elements.length + ' ' + fs.type; });
add('button types', () => { const b = el('button'); const r = [b.type]; for (const v of ['reset', 'BUTTON', 'menu', 'x', '']) { b.setAttribute('type', v); r.push(b.type); } return r.join(','); });
add('button form props', () => { const b = el('button'); const r = [b.formAction === doc.URL, b.formEnctype, b.formMethod]; b.formMethod = 'POST'; b.formEnctype = 'Multipart/Form-Data'; r.push(b.formMethod, b.formEnctype); b.formMethod = 'zz'; b.formEnctype = 'zz'; r.push(b.formMethod, b.formEnctype); return r.map(J).join(' '); });
add('input form props', () => { const b = el('input'); const r = [b.formEnctype, b.formMethod, b.formTarget, b.formNoValidate]; b.formMethod = 'POST'; r.push(b.formMethod); return r.map(J).join(' '); });
add('input size etc', () => { const i = el('input'); return [i.maxLength, i.minLength, i.width, i.height, i.autocomplete, i.accept, i.alt, i.src, i.multiple, i.required, i.readOnly, i.dirName, i.defaultValue, i.defaultChecked].map(J).join(' '); });
add('input numeric attrs', () => { const i = el('input'); const r = []; for (const v of ['-1', '0', '5', 'x', '2147483648', '3.9']) { i.setAttribute('maxlength', v); i.setAttribute('minlength', v); r.push(i.maxLength + '/' + i.minLength); } return r.join(' '); });
add('input maxLength set -1', () => { const i = el('input'); try { i.maxLength = -1; } catch (e) { return e.name; } return 'ok'; });
add('input type switching values', () => { const i = el('input', { value: 'v1' }); const r = []; for (const t of ['checkbox', 'text', 'hidden', 'number', 'text', 'file', 'text', 'range', 'text']) { i.type = t; r.push(t + ':' + J(i.value)); } return r.join(' '); });
add('input dirty then type', () => { const i = el('input', { value: 'a' }); i.value = 'b'; const r = []; for (const t of ['hidden', 'text', 'checkbox', 'text']) { i.type = t; r.push(J(i.value) + J(i.getAttribute('value'))); } return r.join(' '); });
add('input checked state', () => { const i = el('input', { type: 'checkbox' }); const r = [i.checked]; i.setAttribute('checked', ''); r.push(i.checked); i.checked = false; i.setAttribute('checked', ''); i.removeAttribute('checked'); i.setAttribute('checked', ''); r.push(i.checked); i.defaultChecked = false; r.push(i.checked, i.hasAttribute('checked')); return r.join(','); });
add('input clone', () => { const i = el('input', { value: 'a', checked: '', type: 'checkbox' }); i.value = 'b'; i.checked = false; const c = i.cloneNode(); const t = el('input', { value: 'a' }); t.value = 'b'; const tc = t.cloneNode(); return [c.checked, c.value, tc.value, tc.defaultValue].join(','); });
add('radio groups', () => { const f = el('form'); const a = el('input', { type: 'radio', name: 'g' }), b = el('input', { type: 'radio', name: 'g' }), c = el('input', { type: 'radio', name: 'g', checked: '' }), d = el('input', { type: 'radio' }), e = el('input', { type: 'radio' }); f.append(a, b, c, d, e); const r = [a.checked, b.checked, c.checked]; a.checked = true; r.push(a.checked, c.checked); d.checked = true; e.checked = true; r.push(d.checked, e.checked); c.name = 'other'; b.checked = true; r.push(a.checked, b.checked, c.checked); return r.join(','); });
add('radio detached groups', () => { const p = el('legend'), a = el('input', { type: 'radio', name: 'g' }), b = el('input', { type: 'radio', name: 'g' }); p.append(a, b); a.checked = true; b.checked = true; const q = el('input', { type: 'radio', name: 'g' }); q.checked = true; return [a.checked, b.checked, q.checked].join(','); });
add('radio required msg', () => { const a = el('input', { type: 'radio', name: 'g', required: '' }), b = el('input', { type: 'radio', name: 'g' }); const p = el('legend'); p.append(a, b); const r = [a.validity.valueMissing, b.validity.valueMissing, b.validationMessage]; b.checked = true; r.push(a.validity.valueMissing); return r.join('|'); });
add('checkbox required', () => { const c = el('input', { type: 'checkbox', required: '' }); return [c.validity.valueMissing, c.validationMessage, c.willValidate].join('|'); });
add('file required', () => { const c = el('input', { type: 'file', required: '' }); return [c.validity.valueMissing, c.validationMessage, c.value].join('|'); });
add('select validity', () => { const s = mk(['', 'x'], { required: '' }); const r = [s.validity.valueMissing, s.validationMessage]; s.value = 'x'; r.push(s.validity.valueMissing); s.multiple = true; s.value = ''; r.push(s.validity.valueMissing); return r.join('|'); });
add('select placeholder size', () => { const s = mk(['', 'x'], { required: '', size: '3' }); return [s.validity.valueMissing, sel(s)].join('|'); });
add('submit/button willValidate', () => ['submit', 'button', 'reset', 'image', 'hidden', 'text'].map((t) => el('input', { type: t }).willValidate).join(','));
add('datalist barred', () => { const d = el('datalist'), i = el('input', { required: '' }); d.append(i); return i.willValidate + ',' + i.validity.valid + ',' + i.checkValidity(); });
add('validity object', () => { const i = el('input', { required: '' }); const v = i.validity; return [v === i.validity, v.constructor.name, Object.keys(v).length, v.valid, Object.getOwnPropertyNames(ValidityState.prototype).sort().join(',')].join('|'); });
out.misc = rows.splice(0).join('\n');

// activation and events on a connected tree
const log = [];
const click = (t) => t.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true }));
const watch = (t, types) => types.forEach((ty) => t.addEventListener(ty, (e) => log.push(ty + ':' + (e.target.checked === undefined ? '' : e.target.checked) + (e.defaultPrevented ? '!' : ''))));
const run = (label, fn) => { log.length = 0; let r; try { r = fn(); } catch (e) { r = 'throws ' + e.name; } rows.push(label + ' => ' + (r === undefined ? '' : r + ' ') + log.join(' ')); };
run('checkbox click', () => { const c = el('input', { type: 'checkbox' }); root.append(c); watch(c, ['click', 'input', 'change']); click(c); const r = c.checked; click(c); c.remove(); return r + ',' + c.checked; });
run('checkbox indeterminate', () => { const c = el('input', { type: 'checkbox' }); root.append(c); c.indeterminate = true; click(c); const r = c.indeterminate; c.remove(); return r; });
run('checkbox canceled', () => { const c = el('input', { type: 'checkbox' }); root.append(c); watch(c, ['click', 'input', 'change']); c.addEventListener('click', (e) => e.preventDefault()); c.indeterminate = true; click(c); const r = c.checked + ',' + c.indeterminate; c.remove(); return r; });
run('checkbox disconnected', () => { const c = el('input', { type: 'checkbox' }); watch(c, ['click', 'input', 'change']); click(c); return c.checked; });
run('checkbox disabled', () => { const c = el('input', { type: 'checkbox', disabled: '' }); root.append(c); watch(c, ['click', 'input', 'change']); click(c); const r = c.checked; c.remove(); return r; });
run('radio click', () => { const f = el('form'), a = el('input', { type: 'radio', name: 'g' }), b = el('input', { type: 'radio', name: 'g' }); f.append(a, b); root.append(f); watch(f, ['input', 'change']); click(a); click(b); click(b); const r = a.checked + ',' + b.checked; f.remove(); return r; });
run('radio canceled', () => { const f = el('form'), a = el('input', { type: 'radio', name: 'g', checked: '' }), b = el('input', { type: 'radio', name: 'g' }); f.append(a, b); root.append(f); b.addEventListener('click', (e) => e.preventDefault()); click(b); const r = a.checked + ',' + b.checked; f.remove(); return r; });
run('label click', () => { const c = el('input', { type: 'checkbox', id: 'lc' }), l = el('label', { for: 'lc' }); root.append(c, l); watch(c, ['click', 'input', 'change']); click(l); const r = c.checked; c.remove(); l.remove(); return r; });
run('label wraps button', () => { const c = el('input', { type: 'checkbox', id: 'lc2' }), l = el('label', { for: 'lc2' }), b = el('button', { type: 'button' }); l.append(b); root.append(c, l); click(b); const r = c.checked; c.remove(); l.remove(); return r; });
run('invalid event', () => { const t = el('input', { required: '' }); t.addEventListener('invalid', (e) => log.push('invalid:' + e.bubbles + e.cancelable + e.target.localName)); const r = [t.checkValidity(), t.reportValidity()]; return r.join(','); });
run('form checkValidity', () => { const f = el('form'), a = el('input', { required: '', name: 'a' }), b = el('select', { required: '', name: 'b' }), c = el('input', { name: 'c' }); b.append(el('option', { value: '' })); f.append(a, b, c); f.addEventListener('invalid', (e) => log.push('inv:' + e.target.name), true); return f.checkValidity() + ',' + f.reportValidity(); });
run('input event user-less', () => { const i = el('input'); root.append(i); watch(i, ['input', 'change']); i.value = 'x'; i.stepUp === undefined; i.remove(); });
out.events = rows.splice(0).join('\n');
return out;
