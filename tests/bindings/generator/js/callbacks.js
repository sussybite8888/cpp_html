// Callback functions (WebIDL section 3.11) and callback interfaces (section 3.12): argument and result
// conversion, exception reporting versus rethrowing, `this`, the callable check, and a stored callback kept
// alive through traceJS across a GC.

test(() => {
  const t = new TestThing();
  let seen;
  assert_equals(t.invokeCallback(function (x, s) {
    'use strict';
    seen = [x, s, this];
    return x + 1;
  }, 5), 6);
  assert_equals(seen[0], 5);
  assert_equals(seen[1], 'cb');
  assert_equals(seen[2], undefined, 'callback functions are called with an undefined this');
}, 'callback function invocation');

test(() => {
  const t = new TestThing();
  assert_equals(t.invokeCallback(() => '12.7', 0), 12, 'the result converts to long');
  assert_throws_js(TypeError, () => t.invokeCallback({}, 1), 'not callable');
  assert_throws_js(TypeError, () => t.invokeCallback(null, 1));
}, 'callback result conversion and the callable check');

test(() => {
  const t = new TestThing();
  takeReportedErrors();
  assert_equals(t.invokeCallback(() => { throw new Error('inside'); }, 1), 0, 'a reported exception gives the default');
  assert_equals(takeReportedErrors(), 1, 'the exception was reported');
  assert_equals(t.invokeCallback(() => Symbol(), 1), 0, 'a failed result conversion is reported too');
  assert_equals(takeReportedErrors(), 1);
}, 'exceptions in callbacks are reported');

test(() => {
  const t = new TestThing();
  assert_true(t.invokeRethrowing(() => 1));
  assert_throws_js(RangeError, () => t.invokeRethrowing(() => { throw new RangeError('re'); }),
                   'the C++ caller rethrows the original exception (ExceptionState::Kind::JSException)');
  assert_equals(takeReportedErrors(), 0, 'nothing was reported');
}, 'rethrown callback exceptions');

test(() => {
  const t = new TestThing();
  const obj = {
    prefix: 'p',
    handle(v) {
      return this.prefix + v;
    }
  };
  assert_equals(t.invokeInterface(obj, 3), 'p3', 'the operation is called with the object as this');
  assert_equals(t.invokeInterface(v => 'f' + v, 4), 'f4', 'a callable object is the operation itself');
  assert_throws_js(TypeError, () => t.invokeInterface(5, 1), 'a primitive is not a callback interface');
  takeReportedErrors();
  assert_equals(t.invokeInterface({}, 1), '', 'a missing operation throws a TypeError, reported');
  assert_equals(takeReportedErrors(), 1);
  let getterCalls = 0;
  const lazy = {
    get handle() {
      ++getterCalls;
      return v => 'g' + v;
    }
  };
  assert_equals(t.invokeInterface(lazy, 1), 'g1');
  assert_equals(t.invokeInterface(lazy, 2), 'g2');
  assert_equals(getterCalls, 2, 'the operation is looked up on every call');
}, 'callback interfaces');

test(() => {
  const t = new TestThing();
  let got;
  assert_array_equals(t.invokeSequenceCallback(values => {
    got = values;
    return values.map(v => 'v' + v);
  }), ['v1', 'v2', 'v3']);
  assert_array_equals(got, [1, 2, 3], 'sequence arguments become arrays');
}, 'sequence arguments and results of callbacks');

test(() => {
  const t = new TestThing('stored');
  let calls = [];
  t.storeCallback(thing => calls.push(thing));
  collectGarbage();
  t.fireStored();
  assert_equals(calls.length, 1, 'the stored callback survived a GC (reported by traceJS)');
  assert_equals(calls[0], t);
  t.storeCallback(null);
  t.fireStored();
  assert_equals(calls.length, 1);
}, 'a stored callback stays alive while its owner does');
