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
  let busy = 0, done = false;
  (function spin() { if (!done && ++busy < 1000) setTimeout(spin, 0); })();
  requestIdleCallback((deadline) => { done = true; resolve(); }, {timeout: 1});
}), 'a timeout bounds the wait');

test(function() {
  assert_throws_js(TypeError, () => requestIdleCallback());
  assert_throws_js(TypeError, () => requestIdleCallback(1));
  assert_equals(cancelIdleCallback(12345), undefined);
}, 'argument errors');

// Cooperative Scheduling §5.2: a callback posted during an idle period runs in the next one, so a self-rescheduling callback
// leaves the clock running. Each shape keeps posting from inside a period: directly, from a microtask, from another task.
function keepsTheClockRunning(name, start) {
  promise_test(() => new Promise((resolve, reject) => {
    let stop = false, idle = 0, raf = false;
    start(() => stop, () => ++idle);
    requestAnimationFrame(() => { raf = true; });
    const t0 = performance.now();
    setTimeout(() => {
      stop = true;
      try {
        assert_true(raf, 'the frame ran');
        assert_greater_than(idle, 1, 'idle callbacks ran');
        assert_less_than(idle, 20, 'one per idle period, not as fast as the loop goes');
        assert_greater_than(performance.now() - t0, 99);
        resolve();
      } catch (e) { reject(e); }
    }, 100);
  }), name);
}
keepsTheClockRunning('a recursive requestIdleCallback lets timers and frames run', (stopped, count) => {
  (function f() { count(); if (!stopped()) requestIdleCallback(f); })();
});
keepsTheClockRunning('so does one that awaits each callback', async (stopped, count) => {
  while (!stopped()) { count(); await new Promise((r) => requestIdleCallback(r)); }
});
keepsTheClockRunning('so does one that goes through a message', (stopped, count) => {
  const channel = (e) => { if (e.data === 'idle' && !stopped()) requestIdleCallback(f); };
  addEventListener('message', channel);
  function f() { count(); postMessage('idle', '*'); }
  requestIdleCallback(f);
});
promise_test(async function() {
  // Across windows of the page: the period is the page's, or two frames could hand a callback back and forth for ever.
  const child = document.createElement('iframe');
  document.documentElement.appendChild(child);
  const w = child.contentWindow;
  let stop = false, idle = 0;
  function a() { ++idle; if (!stop) w.requestIdleCallback(b); }
  function b() { ++idle; if (!stop) requestIdleCallback(a); }
  requestIdleCallback(a);
  await new Promise((r) => setTimeout(r, 100));
  stop = true;
  assert_greater_than(idle, 1);
  assert_less_than(idle, 20);
  child.remove();
}, 'a callback that bounces between two frames');
promise_test(() => new Promise((resolve, reject) => {
  const log = [];
  requestIdleCallback(() => {
    log.push('a');
    requestIdleCallback(() => log.push('nested'));
  });
  requestIdleCallback(() => log.push('b'));
  setTimeout(() => {
    try { assert_array_equals(log, ['a', 'b', 'nested']); resolve(); } catch (e) { reject(e); }
  }, 200);
}), 'a period runs what was queued before it; what it queues waits');
promise_test(() => new Promise((resolve, reject) => {
  let ran = false;
  requestIdleCallback(() => {
    cancelIdleCallback(requestIdleCallback(() => { ran = true; }));
    setTimeout(() => { try { assert_false(ran); resolve(); } catch (e) { reject(e); } }, 200);
  });
}), 'a held callback can still be cancelled');
promise_test(() => new Promise((resolve, reject) => {
  const start = performance.now();
  requestIdleCallback(() => {
    requestIdleCallback((d) => {
      try {
        assert_true(d.didTimeout);
        assert_less_than(performance.now() - start, 45);
        resolve();
      } catch (e) { reject(e); }
    }, {timeout: 5});
  });
}), 'a timeout also bounds a held callback');
