// queueMicrotask and reportError (HTML §8.1.7.2, §8.1.4.6): one FIFO microtask queue shared with promise
// reactions; a throwing microtask is reported and the queue goes on.
setup({ allow_uncaught_exception: true });  // the throwing microtask and reportError raise window error events
async_test(t => {
  const order = [];
  queueMicrotask(() => order.push(1));
  Promise.resolve().then(() => order.push(2));
  queueMicrotask(() => { order.push(3); throw new Error("reported, not fatal"); });
  queueMicrotask(() => order.push(4));
  order.push(0);
  setTimeout(t.step_func_done(() => assert_array_equals(order, [0, 1, 2, 3, 4])), 0);
}, "microtasks run in FIFO order after the script");

test(() => {
  assert_equals(typeof reportError, "function");
  reportError(new Error("reported"));
  assert_throws_js(TypeError, () => queueMicrotask(5));
}, "reportError reports without throwing");

promise_test(async () => {
  const p = Promise.reject(new Error("handled later"));
  await new Promise(resolve => setTimeout(resolve, 0));
  let caught = null;
  await p.catch(e => { caught = e; });
  assert_equals(caught.message, "handled later");
}, "a rejection handled after a task");
