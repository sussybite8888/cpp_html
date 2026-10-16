// Smoke test: every harness entry point passes (html_render --script-test must exit 0 and print PASS lines).
test(function () {
  assert_true(true, 'true');
  assert_false(false, 'false');
  assert_equals(1 + 1, 2, 'numbers');
  assert_equals('a' + 'b', 'ab', 'strings');
  assert_not_equals(0, -0, 'SameValue distinguishes zeros');
  assert_array_equals([1, 2, 3], [1, 2, 3], 'arrays');
  assert_object_equals({a: 1, b: {c: 2}}, {a: 1, b: {c: 2}}, 'objects');
  assert_approx_equals(0.1 + 0.2, 0.3, 1e-9, 'approx');
  assert_less_than(1, 2);
  assert_greater_than_equal(2, 2);
  assert_regexp_match('cpp_html', /html$/);
  assert_class_string([], 'Array');
}, 'synchronous assertions');

test('name-first form', function () {
  assert_throws_js(TypeError, function () { null.x; });
  assert_throws_js(RangeError, function () { new Array(-1); });
});

async_test(function (t) {
  setTimeout(t.step_func_done(function () { assert_true(true); }), 50);
}, 'async_test completes from a timer');

promise_test(function () {
  return Promise.resolve(42).then(function (v) { assert_equals(v, 42); });
}, 'promise_test resolves');

promise_test(function (t) {
  return new Promise(function (resolve) { t.step_timeout(resolve, 3000); });
}, 'promise_test waits for a long virtual timer');

test(function () {
  var order = [];
  queueMicrotask(function () { order.push('microtask'); });
  order.push('sync');
  assert_array_equals(order, ['sync']);
}, 'microtasks run after the current script');

test(function () {
  assert_equals(typeof globalThis, 'object');
  assert_equals(typeof console.log, 'function');
  assert_true(Date.now() > 0);
}, 'bootstrap globals exist');
