// HTML §8.1.4.6 "report an exception" through window.onerror and error listeners (the harness's handled-error escape:
// a handled error is no harness error).
promise_test(() => new Promise((resolve, reject) => {
  window.onerror = function(message, source, line, column, error) {
    window.onerror = null;
    try {
      assert_regexp_match(String(message), /boom/);
      assert_equals(typeof source, 'string');
      assert_true(line > 0);
      assert_true(error instanceof RangeError);
      resolve();
    } catch (e) { reject(e); }
    return true;
  };
  setTimeout(() => { throw new RangeError('boom'); }, 0);
}), 'window.onerror gets the five arguments and can handle the error');

promise_test(() => new Promise((resolve) => {
  function listener(e) {
    removeEventListener('error', listener);
    e.preventDefault();
    assert_true(e instanceof ErrorEvent);
    assert_true(e.error instanceof TypeError);
    resolve();
  }
  addEventListener('error', listener);
  requestAnimationFrame(() => { throw new TypeError('from a frame'); });
}), 'a cancelled error event counts as handled');

promise_test(() => new Promise((resolve) => {
  let got = false;
  window.onerror = () => { got = true; return true; };
  queueMicrotask(() => { throw new Error('micro'); });
  scheduler.postTask(() => { window.onerror = null; assert_true(got); resolve(); });
}), 'microtask exceptions are reported');

promise_test(() => new Promise((resolve) => {
  let got = 0;
  window.onerror = () => { got++; return true; };
  reportError(new Error('reported'));
  assert_equals(got, 1, 'synchronously');
  window.onerror = null;
  resolve();
}), 'reportError');
