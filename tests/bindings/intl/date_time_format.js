// Intl.DateTimeFormat and Date.prototype.toLocale* (ECMA-402 §11, §19.4), essentials of test262
// intl402/DateTimeFormat/** (styles, components, time zones, hour cycles, formatToParts, formatRange,
// resolvedOptions) checked against Chrome en-US output.
var D = Date.UTC(2024, 0, 5, 14, 3, 9, 45);
function df(o, v) { return new Intl.DateTimeFormat('en-US', Object.assign({timeZone: 'UTC'}, o)).format(v); }

test(function() {
  assert_equals(df({}, D), '1/5/2024');
  assert_equals(new Date(D).toLocaleString('en-US', {timeZone: 'UTC'}), '1/5/2024, 2:03:09 PM');
  assert_equals(new Date(D).toLocaleTimeString('en-US', {timeZone: 'UTC'}), '2:03:09 PM');
  assert_equals(new Date(NaN).toLocaleString(), 'Invalid Date');
  assert_equals(df({dateStyle: 'full', timeStyle: 'full'}, D), 'Friday, January 5, 2024 at 2:03:09 PM Coordinated Universal Time');
  assert_equals(df({dateStyle: 'medium', timeStyle: 'short'}, D), 'Jan 5, 2024, 2:03 PM');
  assert_equals(df({dateStyle: 'short'}, D), '1/5/24');
  assert_throws_js(TypeError, function() { df({dateStyle: 'short', hour: 'numeric'}, D); });
  assert_throws_js(RangeError, function() { df({}, NaN); });
}, 'Styles and defaults');

test(function() {
  assert_equals(df({weekday: 'short', year: 'numeric', month: 'short', day: 'numeric'}, D), 'Fri, Jan 5, 2024');
  assert_equals(df({year: 'numeric', month: 'long'}, D), 'January 2024');
  assert_equals(df({month: '2-digit', day: '2-digit', year: 'numeric'}, D), '01/05/2024');
  assert_equals(df({hour: '2-digit', minute: '2-digit'}, D), '02:03 PM');
  assert_equals(df({hour: 'numeric', minute: '2-digit', hour12: false}, Date.UTC(2024, 0, 1, 0, 30)), '00:30');
  assert_equals(df({hour: 'numeric', minute: '2-digit', hourCycle: 'h24'}, Date.UTC(2024, 0, 1, 0, 30)), '24:30');
  assert_equals(df({hour: 'numeric', minute: 'numeric', second: 'numeric', fractionalSecondDigits: 3}, D), '2:03:09.045 PM');
  assert_equals(df({hour: 'numeric', dayPeriod: 'long'}, D), '2 in the afternoon');
  assert_equals(df({year: 'numeric', era: 'short'}, Date.UTC(-50, 0, 1)), '51 BC');
}, 'Component options');

test(function() {
  assert_equals(df({timeZone: 'America/New_York', timeStyle: 'long'}, D), '9:03:09 AM EST');
  assert_equals(df({timeZone: 'America/New_York', timeStyle: 'long'}, Date.UTC(2024, 6, 1, 12)), '8:00:00 AM EDT');
  assert_equals(df({timeZone: 'Asia/Kolkata', hour: 'numeric', minute: 'numeric', timeZoneName: 'short'}, D), '7:33 PM GMT+5:30');
  assert_equals(df({timeZone: '+05:30', timeZoneName: 'longOffset'}, D), '1/5/2024, GMT+05:30');
  assert_equals(new Intl.DateTimeFormat('en', {timeZone: 'america/los_angeles'}).resolvedOptions().timeZone, 'America/Los_Angeles');
  assert_equals(new Intl.DateTimeFormat('en', {timeZone: 'Etc/UTC'}).resolvedOptions().timeZone, 'UTC');
  assert_throws_js(RangeError, function() { new Intl.DateTimeFormat('en', {timeZone: 'Mars/Phobos'}); });
  assert_equals(typeof new Intl.DateTimeFormat().resolvedOptions().timeZone, 'string');
}, 'Time zones');

test(function() {
  var parts = new Intl.DateTimeFormat('en-US', {timeZone: 'UTC', timeStyle: 'medium'}).formatToParts(D);
  assert_array_equals(parts.map(function(p) { return p.type; }),
                      ['hour', 'literal', 'minute', 'literal', 'second', 'literal', 'dayPeriod']);
  var f = new Intl.DateTimeFormat('en-US', {timeZone: 'UTC', month: 'short', day: 'numeric'});
  assert_equals(f.formatRange(D, D + 3 * 864e5), 'Jan 5 – 8');
  assert_equals(new Intl.DateTimeFormat('en-US', {timeZone: 'UTC', hour: 'numeric', minute: 'numeric'}).formatRange(D, D + 72e5), '2:03 – 4:03 PM');
  assert_equals(JSON.stringify(f.formatRangeToParts(D, D + 864e5).map(function(p) { return p.source; })),
                '["shared","shared","startRange","shared","endRange"]');
  var ro = new Intl.DateTimeFormat('en-US-u-hc-h23', {timeZone: 'UTC', hour: 'numeric'}).resolvedOptions();
  assert_equals(ro.hourCycle, 'h23');
  assert_equals(ro.hour12, false);
  assert_equals(ro.hour, '2-digit');
  assert_equals(ro.locale, 'en-US-u-hc-h23');
}, 'formatToParts, formatRange and resolvedOptions');
