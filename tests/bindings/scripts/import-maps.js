// Import maps registered by the page (HTML §8.1.5.6): bare and prefix mappings, null entries, scopes,
// and a second map merged without overriding the first.
promise_test(async () => {
  const m = await import("bare-name");
  assert_equals(m.default, "mapped target");
  const viaPrefix = await import("lib/a.mjs");
  assert_equals(viaPrefix.a, "ab");
  const second = await import("second");
  assert_equals(second.b, "b");
}, "top-level imports from two merged maps (the first rule wins)");

promise_test(async () => {
  const scoped = await import("./resources/uses-bare.mjs");  // inside the ./resources/ scope
  assert_equals(scoped.default, "scoped target");
}, "a scope applies to modules under its prefix");

promise_test(async () => {
  let error = null;
  try { await import("blocked"); } catch (e) { error = e; }
  assert_true(error instanceof TypeError);
}, "a null mapping blocks the specifier");
