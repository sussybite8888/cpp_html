// HTML §9.3.3 window.postMessage: structured clone, target origins, event shape, ordering.
function nextMessage(target) {
  return new Promise((resolve) => {
    target.addEventListener('message', function handler(e) {
      target.removeEventListener('message', handler);
      resolve(e);
    });
  });
}

promise_test(async function() {
  const value = {a: [1, 2], s: 'x', d: new Date(5), m: new Map([[1, 2]])};
  const pending = nextMessage(window);
  postMessage(value, '*');
  const e = await pending;
  assert_true(e instanceof MessageEvent);
  assert_not_equals(e.data, value);
  assert_array_equals(e.data.a, [1, 2]);
  assert_equals(e.data.d.getTime(), 5);
  assert_equals(e.data.m.get(1), 2);
  assert_equals(e.origin, 'null');
  assert_equals(e.source, window);
  assert_equals(e.lastEventId, '');
  assert_equals(e.isTrusted, true);
  assert_equals(e.bubbles, false);
  assert_equals(e.cancelable, false);
}, 'a message carries a clone, the origin and the source');

promise_test(async function() {
  const buffer = new ArrayBuffer(8);
  const pending = nextMessage(window);
  postMessage(buffer, {targetOrigin: '*', transfer: [buffer]});
  assert_equals(buffer.byteLength, 0, 'transferred');
  assert_equals((await pending).data.byteLength, 8);
}, 'options and transfer');

promise_test(async function() {
  const log = [];
  const handler = (e) => log.push(e.data);
  addEventListener('message', handler);
  postMessage('one', '*');
  setTimeout(() => log.push('timer'), 0);
  postMessage('two', '*');
  Promise.resolve().then(() => log.push('micro'));
  await new Promise((r) => setTimeout(r, 10));
  removeEventListener('message', handler);
  assert_equals(log[0], 'micro');
  assert_array_equals(log.filter((x) => x !== 'micro' && x !== 'timer'), ['one', 'two']);
}, 'messages are tasks, delivered in order');

test(function() {
  assert_throws_dom('SyntaxError', () => postMessage(1, 'not a url'));
  assert_throws_dom('DataCloneError', () => postMessage(() => 1, '*'));
  assert_throws_js(TypeError, () => postMessage());
}, 'errors are thrown synchronously');

promise_test(async function() {
  let got = 0;
  const handler = () => got++;
  addEventListener('message', handler);
  postMessage('dropped', 'https://other.example/');
  postMessage('kept', '*');
  await new Promise((r) => setTimeout(r, 10));
  removeEventListener('message', handler);
  assert_equals(got, 1);
}, 'a non-matching targetOrigin drops the message');

promise_test(async function() {
  const pending = nextMessage(window);
  window.onmessage = () => {};
  postMessage('h', '/');
  assert_equals((await pending).data, 'h');
  window.onmessage = null;
}, '"/" targets the sender\'s own origin');
