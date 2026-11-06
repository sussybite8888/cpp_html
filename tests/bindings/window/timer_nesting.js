// In a file of its own: the nesting level is that of the running timer task, so a test after other timer tests starts deep.
promise_test(() => new Promise((resolve, reject) => {
  // Nesting clamp (HTML §8.6 step 11, Chrome: no 1 ms minimum): five levels at 0, then at least 4 ms.
  let depth = 0, last = performance.now();
  const deltas = [];
  (function step() {
    const now = performance.now();
    deltas.push(now - last);
    last = now;
    if (++depth < 8) setTimeout(step, 0);
    else {
      try {
        assert_true(deltas.slice(1, 5).every((d) => d < 4), 'the first levels are not clamped: ' + deltas);
        assert_true(deltas[deltas.length - 1] >= 3.9, 'deep levels are: ' + deltas);
        resolve();
      } catch (e) { reject(e); }
    }
  })();
}), 'nested timers clamp to 4 ms after five levels');
