// Promise-returning operations (WebIDL section 3.6.9 / 3.7.7): results become promises, and every exception
// (argument conversion, this checks, missing arguments, a set ExceptionState) becomes a rejection instead of
// a throw.

promise_test(() => {
  const t = new TestThing();
  const p = t.asyncValue(21);
  assert_true(p instanceof Promise);
  return p.then(v => assert_equals(v, 42));
}, 'a resolved promise result');

promise_test(() => {
  const t = new TestThing();
  let threw = false;
  let p;
  try {
    p = t.asyncFail('boom');
  } catch (e) {
    threw = true;
  }
  assert_false(threw, 'a promise-returning operation never throws');
  return p.then(() => assert_unreached('fulfilled'), e => {
    assert_true(e instanceof DOMException);
    assert_equals(e.name, 'InvalidStateError');
    assert_equals(e.message, "Failed to execute 'asyncFail' on 'TestThing': boom", 'rejections carry the Chrome prefix too');
    assert_equals(e.code, 11);
  });
}, 'an ExceptionState set by the C++ call rejects');

promise_test(() => {
  const t = new TestThing();
  return t.asyncEnforced(2 ** 40).then(() => assert_unreached('fulfilled'), e => {
    assert_true(e instanceof TypeError, String(e));
    assert_true(e.message.startsWith("Failed to execute 'asyncEnforced' on 'TestThing': "), e.message);
  });
}, 'an argument conversion error rejects');

promise_test(() => {
  const t = new TestThing();
  return t.asyncValue().then(() => assert_unreached('fulfilled'), e => assert_true(e instanceof TypeError));
}, 'missing arguments reject');

promise_test(() => {
  const p = TestThing.prototype.asyncValue.call({}, 1);
  assert_true(p instanceof Promise);
  return p.then(() => assert_unreached('fulfilled'), e => assert_true(e instanceof TypeError));
}, 'an invalid this rejects');

promise_test(() => {
  const t = new TestThing('async');
  return t.asyncThing().then(v => {
    assert_equals(v, t, 'resolved with the wrapper of the same object');
    assert_equals(v.name, 'async');
  });
}, 'a promise resolved with a platform object');

promise_test(() => {
  const t = new TestThing();
  const order = [];
  const p = t.asyncValue(1).then(v => order.push('then:' + v));
  order.push('sync');
  return p.then(() => assert_array_equals(order, ['sync', 'then:2']));
}, 'reactions run as microtasks');
