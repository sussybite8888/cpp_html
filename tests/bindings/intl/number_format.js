// Intl.NumberFormat and Number/BigInt toLocaleString (ECMA-402 §15, §19.2.1, §19.3.1), essentials of test262
// intl402/NumberFormat/** (constructor options, format, formatToParts, formatRange, resolvedOptions) and the
// github.com hero counter usage (formatToParts of a fractional value).
function nf(o, v) { return new Intl.NumberFormat('en-US', o).format(v); }

test(function() {
  assert_equals((1234567.891).toLocaleString(), '1,234,567.891');
  assert_equals(nf({}, -0), '-0');
  assert_equals(nf({}, NaN), 'NaN');
  assert_equals(nf({}, -Infinity), '-∞');
  assert_equals(nf({maximumFractionDigits: 2}, 1.005), '1.01');
  assert_equals(nf({minimumIntegerDigits: 3, minimumFractionDigits: 2}, 7), '007.00');
  assert_equals(nf({maximumSignificantDigits: 3}, 123456), '123,000');
  assert_equals(nf({useGrouping: false}, 1234567), '1234567');
  assert_equals(nf({useGrouping: 'min2'}, 1234), '1234');
  assert_equals(nf({}, '1234567890123456789012345.5'), '1,234,567,890,123,456,789,012,345.5');
  assert_equals(nf({}, 12345678901234567890n), '12,345,678,901,234,567,890');
  assert_equals((-5n).toLocaleString('en', {style: 'currency', currency: 'USD'}), '-$5.00');
}, 'Decimal formatting');

test(function() {
  assert_equals(nf({maximumFractionDigits: 0, roundingMode: 'halfEven'}, 2.5), '2');
  assert_equals(nf({maximumFractionDigits: 0, roundingMode: 'floor'}, -1.1), '-2');
  assert_equals(nf({maximumFractionDigits: 2, minimumFractionDigits: 2, roundingIncrement: 25}, 1.13), '1.25');
  assert_equals(nf({maximumFractionDigits: 2, maximumSignificantDigits: 2, roundingPriority: 'lessPrecision'}, 1.234), '1.2');
  assert_equals(nf({minimumFractionDigits: 2, trailingZeroDisplay: 'stripIfInteger'}, 3), '3');
  assert_equals([1, 0, -1].map(function(v) { return nf({signDisplay: 'exceptZero'}, v); }).join(' '), '+1 0 -1');
  assert_throws_js(RangeError, function() { nf({roundingIncrement: 3}, 1); });
  assert_throws_js(TypeError, function() { nf({roundingIncrement: 5, maximumSignificantDigits: 2}, 1); });
  assert_throws_js(RangeError, function() { nf({minimumFractionDigits: 3, maximumFractionDigits: 1}, 1); });
  assert_throws_js(RangeError, function() { nf({maximumFractionDigits: 101}, 1); });
}, 'Rounding options (SetNumberFormatDigitOptions)');

test(function() {
  assert_equals(nf({style: 'percent'}, 0.256), '26%');
  assert_equals(nf({style: 'currency', currency: 'JPY'}, 1234.5), '¥1,235');
  assert_equals(nf({style: 'currency', currency: 'CHF'}, 10), 'CHF 10.00');
  assert_equals(nf({style: 'currency', currency: 'USD', currencySign: 'accounting'}, -5), '($5.00)');
  assert_equals(nf({style: 'currency', currency: 'EUR', currencyDisplay: 'name'}, 1), '1.00 euros');
  assert_equals(nf({notation: 'compact'}, 1234567), '1.2M');
  assert_equals(nf({notation: 'compact', compactDisplay: 'long'}, 1234), '1.2 thousand');
  assert_equals(nf({notation: 'scientific'}, 123456), '1.235E5');
  assert_equals(nf({style: 'unit', unit: 'kilometer-per-hour', unitDisplay: 'long'}, 50), '50 kilometers per hour');
  assert_equals(nf({style: 'unit', unit: 'byte', unitDisplay: 'narrow'}, 1024), '1,024B');
  assert_throws_js(TypeError, function() { nf({style: 'currency'}, 1); });
  assert_throws_js(RangeError, function() { nf({style: 'unit', unit: 'parsec'}, 1); });
}, 'Styles and notations');

test(function() {
  var parts = new Intl.NumberFormat('en-US').formatToParts(12345.6);
  assert_equals(JSON.stringify(parts), '[{"type":"integer","value":"12"},{"type":"group","value":","},' +
    '{"type":"integer","value":"345"},{"type":"decimal","value":"."},{"type":"fraction","value":"6"}]');
  var f = new Intl.NumberFormat('en-US', {minimumFractionDigits: 1, maximumFractionDigits: 1});
  assert_equals(f.format(12345.6), '12,345.6');
  assert_equals(f.format, f.format, 'bound format is cached');
  assert_equals([1, 2].map(f.format).join('|'), '1.0|2.0');
  assert_equals(new Intl.NumberFormat('en-US').formatRange(3, 5), '3–5');
  assert_equals(new Intl.NumberFormat('en-US', {style: 'currency', currency: 'USD'}).formatRange(3, 3), '~$3.00');
  assert_throws_js(RangeError, function() { new Intl.NumberFormat().formatRange(NaN, 1); });
  var ro = new Intl.NumberFormat('en-US', {style: 'currency', currency: 'eur'}).resolvedOptions();
  assert_equals(ro.currency, 'EUR');
  assert_equals(ro.minimumFractionDigits, 2);
  assert_equals(ro.useGrouping, 'auto');
}, 'formatToParts, bound format, formatRange, resolvedOptions');

test(function() {
  var order = [];
  var options = new Proxy({}, {get: function(t, k) { order.push(String(k)); return undefined; }});
  new Intl.NumberFormat('en', options);
  assert_array_equals(order.slice(0, 8), ['localeMatcher', 'numberingSystem', 'style', 'currency', 'currencyDisplay',
                                          'currencySign', 'unit', 'unitDisplay']);
  assert_true(order.indexOf('signDisplay') === order.length - 1, 'signDisplay last');
}, 'Options are read in specification order');
