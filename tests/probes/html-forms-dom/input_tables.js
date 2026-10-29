// html-forms-dom: <input> value sanitization, valueAsNumber, validity flags, stepUp/stepDown and validation messages for every
// type, over a table of raw values and attribute sets (one compact string per case). Captured with:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/html-forms-dom/input_tables.js --out tests/probes/html-forms-dom/input_tables.chrome.json
const flagNames = ['valueMissing', 'typeMismatch', 'patternMismatch', 'tooLong', 'tooShort', 'rangeUnderflow', 'rangeOverflow', 'stepMismatch', 'badInput', 'customError'];
const flags = (v) => flagNames.filter((f) => v[f]).map((f) => f.slice(0, 3) + f.slice(-3)).join('+');
const num = (n) => (typeof n === 'number' && Number.isNaN(n) ? 'NaN' : String(n));
const types = ['text', 'search', 'tel', 'url', 'email', 'password', 'date', 'month', 'week', 'time', 'datetime-local', 'number', 'range', 'color', 'checkbox', 'radio', 'hidden'];
const values = ['', 'a', ' a ', 'a\nb', 'A@b.test', 'a@b', ' a@b.test ', 'http://x.test/', '1', '-1.5', '.5', '1e3', '1.', '+1', '0x1', 'Infinity', '1e999', '50', '150', '33',
  '#ABCDEF', '#abc', 'red', '2011-11-18', '2011-02-30', '0000-01-01', '275760-09-13', '275760-09-14', '2011-11', '2011-13', '2011-W46', '2016-W53', '2015-W53',
  '12:30', '12:30:45', '12:30:45.1', '12:30:45.1234', '24:00', '2011-11-18T14:54', '2011-11-18 14:54:39.900', '2011-11-18T14:54:00', '2011-11-18T24:00'];
const attrSets = [{}, { min: '5', max: '60' }, { step: '2', min: '1' }, { step: '0.1' }, { step: 'any' }, { required: '' }, { pattern: '[a-z]+' }, { multiple: '' },
  { min: '2011-06-01', max: '2011-12-31' }, { min: '10:00', max: '20:00', step: '1' }, { min: '2011-W10', max: '2011-W50' }, { min: '2011-05', max: '2011-12' }];
const out = {};
for (const t of types) {
  const rows = [];
  for (const attrs of attrSets) {
    for (const raw of values) {
      const i = document.createElement('input');
      i.setAttribute('type', t);
      for (const k in attrs) i.setAttribute(k, attrs[k]);
      i.value = raw;
      rows.push(JSON.stringify(attrs) + ' ' + JSON.stringify(raw) + ' => ' + JSON.stringify(i.value) + ' n=' + num(i.valueAsNumber) + ' [' + flags(i.validity) + '] ' + i.validationMessage);
    }
  }
  out[t] = rows.join('\n');
}
// Defaults without a value.
out.defaults = types.map((t) => {
  const i = document.createElement('input');
  i.setAttribute('type', t);
  return t + ': ' + JSON.stringify(i.value) + ' n=' + num(i.valueAsNumber) + ' [' + flags(i.validity) + ']';
}).join('\n');
// Stepping.
const stepRows = [];
const stepCases = [['number', {}, ['', '5', '5.5', '-0.5', '1e2']], ['number', { step: '0.1' }, ['0.2', '0.7', '']], ['number', { step: '2', min: '1', max: '10' }, ['', '1', '9', '10', '4']],
  ['number', { min: '0', max: '10' }, ['9.5', '10']], ['number', { max: '5' }, ['9', '3']], ['number', { min: '5' }, ['1', '7']], ['date', { max: '2011-11-20' }, ['2011-11-25']], ['range', {}, ['', '50', '100', '0']], ['range', { step: '25' }, ['50', '30']], ['date', {}, ['', '2011-11-18', '2011-11-30']],
  ['date', { step: '7' }, ['2011-11-18', '2011-11-17']], ['month', {}, ['', '2011-12', '2011-01']], ['week', {}, ['', '2011-W46', '2015-W53']], ['time', {}, ['', '12:30', '23:59']],
  ['time', { step: '0.5' }, ['12:30']], ['datetime-local', {}, ['', '2011-11-18T14:54']], ['datetime-local', { step: '86400' }, ['2011-11-18T00:00']]];
for (const [t, attrs, vals] of stepCases) {
  for (const v of vals) {
    for (const [op, n] of [['stepUp', undefined], ['stepDown', undefined], ['stepUp', 3], ['stepDown', 2], ['stepUp', -1]]) {
      const i = document.createElement('input');
      i.setAttribute('type', t);
      for (const k in attrs) i.setAttribute(k, attrs[k]);
      i.value = v;
      let r;
      try { n === undefined ? i[op]() : i[op](n); r = JSON.stringify(i.value); } catch (e) { r = e.name; }
      stepRows.push(t + JSON.stringify(attrs) + ' ' + JSON.stringify(v) + ' ' + op + '(' + (n === undefined ? '' : n) + ') => ' + r);
    }
  }
}
out.step = stepRows.join('\n');
// valueAsNumber setter.
const setRows = [];
for (const [t, vals] of [['number', [5, 1.25, NaN, 1e21, -0]], ['range', [500, 33, -5]], ['date', [0, 86400000, -62135596800000, 1e18, 1.5]], ['month', [0, 14, -1, 12.7]],
  ['week', [345600000, 1451520000000, 0]], ['time', [3600000, 3723004, 90000000, -1]], ['datetime-local', [0, 1321628079929, 1e18]], ['text', [1]], ['email', [1]]]) {
  for (const v of vals) {
    const i = document.createElement('input');
    i.setAttribute('type', t);
    let r;
    try { i.valueAsNumber = v; r = JSON.stringify(i.value); } catch (e) { r = e.name; }
    setRows.push(t + ' ' + num(v) + ' => ' + r);
  }
}
out.setNumber = setRows.join('\n');
// Localized (en-US) values in range and step messages.
const msgRows = [];
for (const [t, attrs, vals] of [['date', { min: '2011-01-02', max: '2011-12-03' }, ['2011-01-01', '2012-01-01', '2011-06-15']], ['month', { min: '2011-02', max: '2011-09' }, ['2011-01', '2012-01']],
  ['week', { min: '2011-W05', max: '2011-W09' }, ['2011-W01', '2011-W20']], ['time', { min: '02:05', max: '13:07:09' }, ['01:00', '14:00', '00:00']],
  ['time', { step: '0.001' }, ['12:00:00.0005']], ['time', { step: '3600' }, ['00:30', '12:30']], ['datetime-local', { min: '2011-01-02T02:05', max: '2011-01-03T13:07:09' }, ['2011-01-01T00:00', '2011-01-04T12:00']],
  ['datetime-local', { step: '1800' }, ['2011-01-02T00:10']], ['number', { min: '0.5', max: '1000', step: '0.25' }, ['0.1', '2000', '0.6']], ['range', { min: '10', max: '20', step: '5' }, ['12']]]) {
  for (const v of vals) {
    const i = document.createElement('input');
    i.setAttribute('type', t);
    for (const k in attrs) i.setAttribute(k, attrs[k]);
    i.value = v;
    msgRows.push(t + JSON.stringify(attrs) + ' ' + JSON.stringify(v) + ' => ' + JSON.stringify(i.value) + ' [' + flags(i.validity) + '] ' + i.validationMessage);
  }
}
out.messages = msgRows.join('\n');
// Colors accept CSS <color> syntax and keep only the opaque sRGB channels.
const colorRows = [];
for (const v of ['#abc', '#ABCD', '#aabbcc', '#AABBCCDD', 'red', ' RED ', 'rgb(1,2,3)', 'rgba(1,2,3,0.5)', 'hsl(120 100% 50%)', 'transparent', 'currentcolor', 'color(srgb 1 0 0)',
  'color(display-p3 1 0 0)', 'oklch(0.7 0.1 30)', 'abc', '#12', '', 'rgb(300,0,0)', 'lab(50 40 30)', 'canvas', 'color-mix(in srgb, red, blue)', 'hotpink']) {
  const i = document.createElement('input');
  i.setAttribute('type', 'color');
  i.value = v;
  colorRows.push(JSON.stringify(v) + ' => ' + JSON.stringify(i.value));
}
out.colors = colorRows.join('\n');
return out;
