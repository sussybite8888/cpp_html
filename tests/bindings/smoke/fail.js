// Smoke test: a failing assertion makes html_render --script-test exit 1 (the passing test still prints PASS).
test(function () {
  assert_true(true);
}, 'a passing test');

test(function () {
  assert_equals(1, 2, 'one is not two');
}, 'a failing test');
