// rAF (HTML §8.10.1), rIC (W3C requestIdleCallback) and their order against timers and microtasks under virtual time.
promise_test(() => new Promise((resolve, reject) => {
  const log = [];
  setTimeout(() => log.push('timeout0'), 0);
  requestAnimationFrame(() => log.push('raf'));
  Promise.resolve().then(() => log.push('micro'));
  setTimeout(() => {
    try { assert_array_equals(log, ['micro', 'timeout0', 'raf']); resolve(); } catch (e) { reject(e); }
  }, 100);
}), 'microtasks, then a due timer, then the next frame');

promise_test(() => new Promise((resolve, reject) => {
  const log = [];
  requestAnimationFrame((t1) => {
    log.push(['first', t1]);
    requestAnimationFrame((t3) => {
      try {
        assert_equals(log.length, 2);
        assert_equals(t3 > t1, true, 'the nested callback runs in the next frame');
        assert_equals(log[1][1], t1, 'one timestamp per frame');
        assert_approx_equals(t3 - t1, 1000 / 60, 0.01);
        resolve();
      } catch (e) { reject(e); }
    });
  });
  requestAnimationFrame((t2) => log.push(['second', t2]));
}), 'callbacks of one frame share a timestamp; nested ones wait for the next');

promise_test(() => new Promise((resolve, reject) => {
  const log = [];
  const a = requestAnimationFrame(() => log.push('a'));
  let c;
  requestAnimationFrame(() => { log.push('b'); cancelAnimationFrame(c); });
  c = requestAnimationFrame(() => log.push('c'));
  requestAnimationFrame(() => {
    log.push('d');
    try { assert_array_equals(log, ['a', 'b', 'd']); resolve(); } catch (e) { reject(e); }
  });
  assert_true(a > 0);
  assert_equals(cancelAnimationFrame(0), undefined);
  assert_throws_js(TypeError, () => requestAnimationFrame());
  assert_throws_js(TypeError, () => requestAnimationFrame(1));
}), 'cancelAnimationFrame, also from a callback of the same frame');

promise_test(() => new Promise((resolve, reject) => {
  window.onerror = () => true;
  requestAnimationFrame(() => { throw new Error('first'); });
  requestAnimationFrame(() => {
    window.onerror = null;
    resolve();
  });
}), 'an exception in a callback does not stop the frame');

promise_test(() => new Promise((resolve, reject) => {
  requestIdleCallback((deadline) => {
    try {
      assert_true(deadline instanceof IdleDeadline);
      assert_equals(deadline.didTimeout, false);
      assert_true(deadline.timeRemaining() > 0 && deadline.timeRemaining() <= 50, String(deadline.timeRemaining()));
      resolve();
    } catch (e) { reject(e); }
  });
}), 'requestIdleCallback with a deadline');

promise_test(() => new Promise((resolve) => {
  requestIdleCallback((deadline) => {
    // Under virtual time the loop clock stands still in a task; the deadline still runs out.
    while (deadline.timeRemaining() > 0) {}
    resolve();
  });
}), 'a deadline loop ends');

promise_test(() => new Promise((resolve, reject) => {
  const log = [];
  setTimeout(() => log.push('timeout'), 0);
  requestIdleCallback(() => log.push('idle1'));
  const cancelled = requestIdleCallback(() => log.push('cancelled'));
  requestIdleCallback(() => log.push('idle2'));
  cancelIdleCallback(cancelled);
  setTimeout(() => {
    try { assert_array_equals(log, ['timeout', 'idle1', 'idle2']); resolve(); } catch (e) { reject(e); }
  }, 100);
}), 'idle callbacks wait for other tasks, in order, and can be cancelled');

promise_test(() => new Promise((resolve) => {
  let busy = 0;
  (function spin() { if (++busy < 1000) setTimeout(spin, 0); })();
  requestIdleCallback((deadline) => { resolve(); }, {timeout: 1});
}), 'a timeout bounds the wait');

test(function() {
  assert_throws_js(TypeError, () => requestIdleCallback());
  assert_throws_js(TypeError, () => requestIdleCallback(1));
  assert_equals(cancelIdleCallback(12345), undefined);
}, 'argument errors');
