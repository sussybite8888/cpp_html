// Intl namespace and constructor shapes (ECMA-402 §8, §9.1), ported from the essentials of test262
// intl402/Intl/*, intl402/*/constructor-*, intl402/*/prototype/toStringTag, intl402/Intl/getCanonicalLocales/*,
// intl402/Intl/supportedValuesOf/* and intl402/Locale/* (test262 commit 1f1b9d8).
var services = ['Collator', 'DateTimeFormat', 'DisplayNames', 'ListFormat', 'Locale', 'NumberFormat', 'PluralRules',
                'RelativeTimeFormat', 'Segmenter'];

test(function() {
  assert_equals(typeof Intl, 'object');
  assert_equals(Object.prototype.toString.call(Intl), '[object Intl]');
  var d = Object.getOwnPropertyDescriptor(globalThis, 'Intl');
  assert_true(d.writable && d.configurable && !d.enumerable, 'globalThis.Intl descriptor');
  assert_throws_js(TypeError, function() { new Intl(); });
}, 'The Intl object');

test(function() {
  services.forEach(function(name) {
    var C = Intl[name];
    assert_equals(typeof C, 'function', name);
    assert_equals(C.name, name);
    var d = Object.getOwnPropertyDescriptor(Intl, name);
    assert_true(d.writable && d.configurable && !d.enumerable, name + ' descriptor');
    var p = Object.getOwnPropertyDescriptor(C, 'prototype');
    assert_false(p.writable || p.enumerable || p.configurable, name + '.prototype descriptor');
    assert_equals(C.prototype.constructor, C);
    assert_equals(Object.prototype.toString.call(C.prototype), '[object Intl.' + name + ']');
    if (name !== 'Locale') assert_equals(C.supportedLocalesOf.length, 1, name + '.supportedLocalesOf.length');
  });
  assert_equals(Intl.NumberFormat.length, 0);
  assert_equals(Intl.DateTimeFormat.length, 0);
  assert_equals(Intl.DisplayNames.length, 2);
  assert_equals(Intl.Locale.length, 1);
}, 'Constructors, prototypes and @@toStringTag');

test(function() {
  ['PluralRules', 'ListFormat', 'Segmenter', 'RelativeTimeFormat', 'Locale', 'DisplayNames'].forEach(function(name) {
    assert_throws_js(TypeError, function() { Intl[name]('en', {type: 'region'}); }, name + ' without new');
  });
  assert_true(Intl.NumberFormat() instanceof Intl.NumberFormat, 'NumberFormat callable');
  assert_true(Intl.DateTimeFormat() instanceof Intl.DateTimeFormat, 'DateTimeFormat callable');
  assert_true(Intl.Collator() instanceof Intl.Collator, 'Collator callable');
  class Sub extends Intl.NumberFormat {}
  var s = new Sub('en');
  assert_true(s instanceof Sub, 'subclass instance');
  assert_equals(s.format(1234), '1,234');
}, 'Calling without new; subclassing');

test(function() {
  assert_throws_js(TypeError, function() { Intl.NumberFormat.prototype.resolvedOptions.call({}); });
  assert_throws_js(TypeError, function() { Intl.DateTimeFormat.prototype.formatToParts.call(new Intl.NumberFormat(), 0); });
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(Intl.Collator.prototype, 'compare').get.call(1); });
}, 'Methods check their receiver');

test(function() {
  assert_array_equals(Intl.getCanonicalLocales(['EN-us', 'en-US', 'zh-hant-tw']), ['en-US', 'zh-Hant-TW']);
  assert_array_equals(Intl.getCanonicalLocales('iw'), ['he']);
  assert_array_equals(Intl.getCanonicalLocales('en-u-kn-true-ca-gregory'), ['en-u-ca-gregory-kn']);
  assert_array_equals(Intl.getCanonicalLocales(new Intl.Locale('en-GB')), ['en-GB']);
  assert_array_equals(Intl.getCanonicalLocales(), []);
  ['', 'en_US', 'x-private', 'en-', 'de-1996-1996', 'en-u', 'abcd', '123'].forEach(function(bad) {
    assert_throws_js(RangeError, function() { Intl.getCanonicalLocales(bad); }, JSON.stringify(bad));
  });
  assert_throws_js(TypeError, function() { Intl.getCanonicalLocales([1]); });
  assert_array_equals(Intl.NumberFormat.supportedLocalesOf(['en-US', 'en']), ['en-US', 'en']);
}, 'getCanonicalLocales and supportedLocalesOf');

test(function() {
  ['calendar', 'collation', 'currency', 'numberingSystem', 'timeZone', 'unit'].forEach(function(key) {
    var list = Intl.supportedValuesOf(key);
    assert_true(Array.isArray(list) && list.length > 0, key);
    assert_array_equals(list.slice().sort(), list, key + ' sorted');
  });
  assert_true(Intl.supportedValuesOf('currency').indexOf('USD') >= 0);
  assert_equals(Intl.supportedValuesOf('unit').length, 45);
  assert_throws_js(RangeError, function() { Intl.supportedValuesOf('bogus'); });
}, 'Intl.supportedValuesOf');

test(function() {
  var l = new Intl.Locale('EN-latn-us-u-ca-gregory-hc-h12');
  assert_equals(l.toString(), 'en-Latn-US-u-ca-gregory-hc-h12');
  assert_equals(l.baseName, 'en-Latn-US');
  assert_equals(l.calendar, 'gregory');
  assert_equals(l.hourCycle, 'h12');
  assert_equals(l.numeric, false);
  assert_equals(new Intl.Locale('en', {region: 'GB', numeric: true}).toString(), 'en-GB-u-kn');
  assert_equals(new Intl.Locale('zh').maximize().toString(), 'zh-Hans-CN');
  assert_equals(new Intl.Locale('zh-Hant-TW').minimize().toString(), 'zh-TW');
  assert_equals(JSON.stringify(new Intl.Locale('en-US').getWeekInfo()), '{"firstDay":7,"weekend":[6,7]}');
  assert_equals(new Intl.Locale('ar').getTextInfo().direction, 'rtl');
  assert_throws_js(RangeError, function() { new Intl.Locale('en', {hourCycle: 'h25'}); });
  assert_throws_js(TypeError, function() { new Intl.Locale(5); });
}, 'Intl.Locale');
