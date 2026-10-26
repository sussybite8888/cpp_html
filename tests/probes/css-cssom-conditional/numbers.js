// css-cssom-conditional: Chrome's number serialization in specified values (css.md section 7 vectors). Each row is
// "<input>\t<serialized>" where the input is written as `<input>px` into el.style.width and read back.
const el = document.createElement('div');
document.body.appendChild(el);
const inputs = ['33.333333', '85.328125', '0.707106781', '1e-7', '123456789', '100', '-0', '0.5', '1.5', '0.1', '0.000001',
  '0.0000015', '1e-5', '123456', '1234567', '999999.5', '0.9999995', '12345.678', '1e10', '1e21', '-33.333333', '-1e-7',
  '16777216', '2147483647', '0.30000000000000004', '1.0000001', '1e-6', '5e-7', '100.00001', '3.14159265', '2.5e3',
  '65.4321987', '10.000001', '0.123456789', '1e6', '1e5', '999999', '9999995', '4.9999995', '1.2345e-5', '12e-8'];
const rows = [];
for (const v of inputs) {
  el.style.cssText = '';
  el.style.setProperty('margin-left', v + 'px');
  rows.push(v + '\t' + el.style.getPropertyValue('margin-left'));
}
for (const v of ['0.5', '0.333333333', '1.23456789', '1e-7', '2']) {   // unitless: opacity-like clamping avoided, use flex-grow
  el.style.cssText = '';
  el.style.setProperty('flex-grow', v);
  rows.push('flex-grow ' + v + '\t' + el.style.getPropertyValue('flex-grow'));
}
return rows.join('\n');
