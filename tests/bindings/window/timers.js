// HTML §8.6 timers, on the virtual clock, through the WindowOrWorkerGlobalScope binding.
promise_test(() => new Promise((resolve, reject) => {
  const log = [];
  setTimeout(() => log.push('b'), 20);
  setTimeout(() => log.push('a'), 10);
  setTimeout(() => log.push('c'), 20);
  setTimeout(() => {
    try { assert_array_equals(log, ['a', 'b', 'c']); resolve(); } catch (e) { reject(e); }
  }, 30);
}), 'timers fire in deadline order, FIFO among equals');

promise_test(() => new Promise((resolve) => {
  setTimeout((a, b, c) => {
    assert_array_equals([a, b, c], [1, 'two', undefined]);
    assert_equals(this === undefined || this === window, true);
    resolve();
  }, 0, 1, 'two');
}), 'extra arguments reach the callback');

promise_test(() => new Promise((resolve, reject) => {
  window.__stringTimer = (self) => { self === window ? resolve() : reject(new Error('bad this')); };
  setTimeout('__stringTimer(this)', 0);
}), 'a string handler runs as a classic script');

test(function() {
  const a = setTimeout(() => {}, 1e6);
  const b = setInterval(() => {}, 1e6);
  assert_equals(typeof a, 'number');
  assert_true(a > 0 && b > a, 'ids increase in one space');
  clearInterval(a);
  clearTimeout(b);
  assert_equals(clearTimeout(), undefined);
  assert_equals(clearTimeout(0), undefined);
  assert_equals(clearInterval(-3), undefined);
  assert_equals(clearTimeout(1e9), undefined);
  assert_equals(setTimeout.length, 1);
  assert_equals(setInterval.length, 1);
  assert_equals(setTimeout.name, 'setTimeout');
  assert_throws_js(TypeError, () => setTimeout());
  assert_throws_js(TypeError, () => setInterval());
  assert_throws_js(TypeError, () => setTimeout(Symbol()));
  assert_throws_js(TypeError, () => setTimeout.call(1, () => {}));
}, 'ids and argument errors');

promise_test(() => new Promise((resolve, reject) => {
  let n = 0;
  const id = setInterval(() => {
    if (++n === 3) {
      clearInterval(id);
      setTimeout(() => { n === 3 ? resolve() : reject(new Error('interval kept firing')); }, 50);
    }
  }, 1);
}), 'an interval repeats until cleared');

promise_test(() => new Promise((resolve, reject) => {
  let ran = false;
  const id = setTimeout(() => { ran = true; }, 0);
  clearTimeout(id);
  setTimeout(() => { ran ? reject(new Error('ran')) : resolve(); }, 1);
}), 'a cleared timeout never runs');

promise_test(() => new Promise((resolve) => {
  const start = performance.now();
  setTimeout(() => {
    assert_approx_equals(performance.now() - start, 5000, 50);
    resolve();
  }, 5000);
}), 'virtual time: a 5 s timer takes 5 s of loop time');
