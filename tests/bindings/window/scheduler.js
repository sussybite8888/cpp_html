// WICG Prioritized Task Scheduling: scheduler.postTask and scheduler.yield. Order and results follow Chrome
// (tests/probes/browser-core/window_values.chrome.json "order", "postTask").
promise_test(() => new Promise((resolve, reject) => {
  const log = [];
  setTimeout(() => log.push('timeout0'), 0);
  scheduler.postTask(() => log.push('bg'), {priority: 'background'});
  scheduler.postTask(() => log.push('vis'), {priority: 'user-visible'});
  scheduler.postTask(() => log.push('blk'), {priority: 'user-blocking'});
  Promise.resolve().then(() => log.push('micro'));
  setTimeout(() => {
    try { assert_array_equals(log, ['micro', 'blk', 'timeout0', 'vis', 'bg']); resolve(); } catch (e) { reject(e); }
  }, 100);
}), 'priorities order the tasks against each other and other tasks');

promise_test(async function() {
  assert_true(scheduler instanceof Scheduler);
  assert_equals(scheduler, window.scheduler);
  assert_equals(await scheduler.postTask(() => 42), 42);
  assert_equals(await scheduler.postTask(() => Promise.resolve(7)), 7, 'a returned promise is adopted');
  assert_equals(await scheduler.postTask(() => 'd', {delay: 5}), 'd');
  await promise_rejects_js(this, RangeError, scheduler.postTask(() => { throw new RangeError('r'); }));
  await promise_rejects_js(this, TypeError, scheduler.postTask(() => 1, {priority: 'nope'}));
  await promise_rejects_js(this, TypeError, scheduler.postTask(1));
}, 'postTask settles with the callback result');

promise_test(async function() {
  const start = performance.now();
  await scheduler.postTask(() => {}, {delay: 1000});
  assert_approx_equals(performance.now() - start, 1000, 20);
}, 'delay waits on the clock');

promise_test(async function(t) {
  const aborted = new AbortController();
  aborted.abort();
  await promise_rejects_dom(t, 'AbortError', scheduler.postTask(() => assert_unreached(), {signal: aborted.signal}));
  const later = new AbortController();
  let ran = false;
  const queued = scheduler.postTask(() => { ran = true; }, {signal: later.signal});
  const why = new Error('why');
  later.abort(why);
  await promise_rejects_exactly(t, why, queued);
  const delayed = new AbortController();
  const waiting = scheduler.postTask(() => { ran = true; }, {signal: delayed.signal, delay: 100});
  delayed.abort();
  await promise_rejects_dom(t, 'AbortError', waiting);
  await new Promise((r) => setTimeout(r, 200));
  assert_false(ran, 'an aborted task never runs');
}, 'AbortSignal cancels');

promise_test(async function() {
  const log = [];
  assert_equals(await scheduler.yield(), undefined);
  const result = await scheduler.postTask(async () => {
    log.push('task');
    scheduler.postTask(() => log.push('other'));
    await scheduler.yield();
    log.push('continuation');
    return 'done';
  });
  assert_equals(result, 'done');
  await new Promise((r) => setTimeout(r, 1));
  assert_array_equals(log, ['task', 'continuation', 'other'], 'a continuation goes ahead of tasks of its priority');
}, 'yield continues ahead of queued tasks');
