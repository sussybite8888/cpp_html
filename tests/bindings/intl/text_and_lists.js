// Intl.Collator, String.prototype.localeCompare, Intl.Segmenter, ListFormat, RelativeTimeFormat, PluralRules and
// DisplayNames (ECMA-402 §10, §12, §13, §16, §17, §18, §19.1), essentials of test262 intl402/** for each, plus the
// GSAP SplitText pattern of github.com's hero (grapheme segmentation of a heading).
test(function() {
  var c = new Intl.Collator('en');
  assert_equals(['b', 'B', 'a', 'A', 'á'].sort(c.compare).join(''), 'aAábB');
  assert_equals(c.compare('é', 'é'), 0);
  assert_equals('a'.localeCompare('b'), -1);
  assert_equals('a'.localeCompare('A', 'en', {sensitivity: 'base'}), 0);
  assert_equals(['item10', 'item2'].sort(new Intl.Collator('en', {numeric: true}).compare).join(), 'item2,item10');
  assert_equals(new Intl.Collator('en', {caseFirst: 'upper'}).compare('A', 'a'), -1);
  assert_equals(new Intl.Collator('en', {ignorePunctuation: true}).compare('a-b', 'ab'), 0);
  assert_equals(new Intl.Collator('en-u-kn').resolvedOptions().numeric, true);
}, 'Collator and localeCompare');

test(function() {
  var heading = 'Build and ship';
  var chars = Array.from(new Intl.Segmenter(undefined, {granularity: 'grapheme'}).segment(heading), function(s) { return s.segment; });
  assert_equals(chars.length, heading.length);
  assert_equals(chars.join(''), heading);
  var flag = Array.from(new Intl.Segmenter().segment('🇺🇸é'));
  assert_equals(flag.length, 2);
  var words = Array.from(new Intl.Segmenter('en', {granularity: 'word'}).segment("It's 3.14!"));
  assert_equals(JSON.stringify(words.map(function(s) { return [s.segment, s.isWordLike]; })),
                '[["It\'s",true],[" ",false],["3.14",true],["!",false]]');
  var segs = new Intl.Segmenter('en', {granularity: 'sentence'}).segment('Hi. Bye.');
  assert_equals(segs.containing(5).segment, 'Bye.');
  assert_equals(segs.containing(99), undefined);
  assert_equals(Object.prototype.toString.call(segs[Symbol.iterator]()), '[object Segmenter String Iterator]');
  assert_throws_js(RangeError, function() { new Intl.Segmenter('en', {granularity: 'line'}); });
}, 'Segmenter');

test(function() {
  assert_equals(new Intl.ListFormat('en').format(['a', 'b', 'c']), 'a, b, and c');
  assert_equals(new Intl.ListFormat('en', {style: 'short'}).format(['a', 'b']), 'a & b');
  assert_equals(new Intl.ListFormat('en', {type: 'unit', style: 'narrow'}).format(['a', 'b', 'c']), 'a b c');
  assert_throws_js(TypeError, function() { new Intl.ListFormat('en').format(['a', 1]); });
  var rtf = new Intl.RelativeTimeFormat('en', {numeric: 'auto'});
  assert_equals(rtf.format(-1, 'day'), 'yesterday');
  assert_equals(rtf.format(2, 'weeks'), 'in 2 weeks');
  assert_equals(new Intl.RelativeTimeFormat('en', {style: 'narrow'}).format(-5, 'minute'), '5m ago');
  assert_throws_js(RangeError, function() { rtf.format(1, 'decade'); });
  assert_equals(new Intl.PluralRules('en').select(1), 'one');
  assert_equals(new Intl.PluralRules('en', {type: 'ordinal'}).select(22), 'two');
  assert_equals(new Intl.DisplayNames('en', {type: 'region'}).of('DE'), 'Germany');
  assert_equals(new Intl.DisplayNames('en', {type: 'language'}).of('en-GB'), 'British English');
  assert_throws_js(TypeError, function() { new Intl.DisplayNames('en'); });
}, 'ListFormat, RelativeTimeFormat, PluralRules, DisplayNames');

test(function() {
  assert_equals('i'.toLocaleUpperCase('tr'), 'İ');
  assert_equals('I'.toLocaleLowerCase('az'), 'ı');
  assert_equals('i'.toLocaleUpperCase('en'), 'I');
  assert_equals([1234.5, null, 'x'].toLocaleString(), '1,234.5,,x');
  assert_equals([0.5].toLocaleString('en', {style: 'percent'}), '50%');
  assert_equals(new Float32Array([1500]).toLocaleString(), '1,500');
  assert_throws_js(RangeError, function() { (5).toLocaleString('en_US'); });
}, 'Locale-sensitive built-ins');
