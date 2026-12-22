// webapi-device-stubs, the bound members in our engine (harness format): run with
//   html_render --script-test tests/probes/webapi-device-stubs/bindings_test.js
// The exit status also covers teardown: js::Runtime::shutdown CHECKs that no wrapper or QuickJS object is left, so a
// callback kept as a raw JSValue by a queued task aborts the run. Belongs in tests/bindings/webapi_stubs/.
const tick = () => new Promise((resolve) => setTimeout(resolve, 20));
const frame = () => {
  const f = document.createElement('iframe');
  document.body.appendChild(f);
  return f;
};
const churn = () => {
  for (let i = 0; i < 100000; i++) { const a = {}; const b = { a, pad: [i] }; a.b = b; }
};

promise_test(async () => {
  const f = frame();
  const g = f.contentWindow.navigator.geolocation;
  f.remove();
  g.getCurrentPosition(() => {}, () => {});
  assert_equals(typeof g.watchPosition(() => {}, () => {}), 'number');
  await tick();
}, 'geolocation of a removed iframe accepts callbacks');

promise_test(async () => {
  const f = frame();
  const w = f.contentWindow;
  const g = w.navigator.geolocation;
  g.getCurrentPosition(new w.Function(''), new w.Function(''));
  g.watchPosition(new w.Function(''), new w.Function(''));
  navigator.geolocation.getCurrentPosition(new w.Function(''), new w.Function(''));
  w.Notification.requestPermission(new w.Function(''));
  new w.Notification('x').onerror = new w.Function('');
  w.screen.orientation.onchange = new w.Function('');
  f.remove();
  await tick();
}, 'removing an iframe with queued callbacks');

promise_test(async () => {
  const order = [];
  const result = await Notification.requestPermission((p) => order.push('callback ' + p));
  order.push('then ' + result);
  assert_array_equals(order, ['callback denied', 'then denied']);
}, 'requestPermission calls the legacy callback first');

promise_test(async () => {
  let events = 0;
  (() => { new Notification('x').onerror = () => events++; })();
  churn();
  await tick();
  assert_equals(events, 1);
}, 'an unreferenced Notification still gets its error event');

promise_test(async () => {
  navigator.geolocation.mark = 'g';
  const handler = () => {};
  screen.orientation.onchange = handler;
  churn();
  await tick();
  assert_equals(navigator.geolocation.mark, 'g');
  assert_equals(screen.orientation.onchange, handler);
  const status = await navigator.permissions.query({ name: 'geolocation' });
  let seen = 0;
  status.onchange = () => seen++;
  status.dispatchEvent(new Event('change'));
  assert_equals(seen, 1);
}, 'per-document objects keep their handlers and expandos');

test(() => {
  assert_throws_js(TypeError, () => Geolocation.prototype.getCurrentPosition.call({}, () => {}));
  assert_throws_js(TypeError, () => Geolocation.prototype.clearWatch.call({}, 1));
  assert_throws_js(TypeError, () => Object.getOwnPropertyDescriptor(Navigator.prototype, 'permissions').get.call(document));
  assert_throws_js(TypeError, () => Object.getOwnPropertyDescriptor(Screen.prototype, 'orientation').get.call(null));
  assert_throws_js(TypeError, () => Navigator.prototype.vibrate.call(screen, 1));
  assert_throws_js(TypeError, () => Notification.prototype.close.call({}));
}, 'members check their this value');

promise_test(async () => {
  let pulled = 0;
  const endless = { [Symbol.iterator]() { return { next: () => ({ done: false, value: ++pulled }) }; } };
  let name = '';
  await navigator.clipboard.write(endless).catch((e) => { name = e.name; });
  assert_equals(name, 'NotAllowedError');
  assert_equals(pulled, 1);
}, 'clipboard.write stops at the first item');

// Left queued on purpose: these run, or are dropped, as the page is torn down.
test(() => {
  navigator.geolocation.getCurrentPosition(() => {}, () => {});
  navigator.geolocation.watchPosition(() => {}, () => {});
  Notification.requestPermission(() => {});
  new Notification('late').onerror = () => {};
}, 'callbacks still queued at the end of the page');
