// Hostile arguments and stale objects must not crash (WORKPLAN rule 8). Exceptions are fine; the process surviving is
// the test, plus a few values that must stay right.
function poke(object, skip) {
  let names = [];
  try { names = Object.getOwnPropertyNames(object); } catch (e) {}
  for (const name of names) {
    if (skip.has(name)) continue;
    let value;
    try { value = object[name]; } catch (e) { continue; }
    if (typeof value !== 'function' || /^[A-Z]/.test(name)) continue;
    if (!Function.prototype.toString.call(value).includes('[native code]')) continue;  // the harness's own functions
    for (const args of [[], [undefined], [null], [1e20, -1], ['x', 'y', 'z'], [{}, {}, {}], [Symbol.iterator], [() => 1, 1e20], [document.documentElement]]) {
      try { const r = value.apply(object, args); if (r && r.catch) r.catch(() => {}); } catch (e) {}
    }
  }
}

const skip = new Set(['close', 'stop', 'poke', 'test', 'promise_test', 'async_test', 'setup', 'done', 'alert', 'eval', 'Function', 'setTimeout', 'setInterval', 'requestAnimationFrame', 'requestIdleCallback', 'open', 'reportError', 'queueMicrotask', 'postMessage',
  'addEventListener', 'dispatchEvent', 'parseInt', 'parseFloat', 'isNaN', 'isFinite', 'decodeURI', 'decodeURIComponent', 'encodeURI', 'encodeURIComponent', 'escape', 'unescape', 'fetch']);

promise_test(async function() {
  const f = document.createElement('iframe');
  f.srcdoc = '<p>x';
  const loaded = new Promise((r) => { f.onload = r; });
  document.documentElement.appendChild(f);
  await loaded;
  const w = f.contentWindow, nav = w.navigator, scr = w.screen, vv = w.visualViewport, sch = w.scheduler, perf = w.performance;
  const mql = w.matchMedia('screen');
  const proto = Object.getPrototypeOf(w);
  f.remove();
  // Everything still answers, as a detached window.
  poke(w, skip);
  poke(Window.prototype, skip);
  for (const n of ['innerWidth', 'scrollX', 'devicePixelRatio', 'name', 'status', 'length', 'origin', 'isSecureContext', 'frames', 'parent', 'top', 'opener', 'frameElement', 'customElements', 'crypto', 'scheduler', 'performance', 'navigator', 'screen', 'visualViewport', 'locationbar', 'external', 'event']) {
    try { void w[n]; } catch (e) {}
  }
  assert_equals(mql.matches, true);
  assert_equals(nav.platform, 'MacIntel');
  assert_equals(scr.colorDepth, 24);
  assert_equals(vv.width, 0);
  assert_equals(typeof perf.now(), 'number');
  assert_equals(w.setTimeout(() => {}, 0), 0);
  assert_equals(w.setInterval(() => {}, 0), 0);
  assert_equals(w.requestAnimationFrame(() => {}), 0);
  assert_equals(w.requestIdleCallback(() => {}), 0);
  assert_equals(w.open('about:blank', '_self'), null);
  w.close(); w.stop(); w.alert('x'); w.focus(); w.blur();
  w.postMessage({a: 1}, '*');
  assert_equals(sch.postTask(() => 1), undefined, 'a stale scheduler runs nothing');
  assert_equals(sch.yield(), undefined);
  await new Promise((r) => setTimeout(r, 10));
}, 'a detached window and its objects');

test(function() {
  poke(window, skip);
  poke(navigator, new Set());
  poke(screen, new Set());
  poke(visualViewport, new Set());
  poke(matchMedia('screen'), new Set());
  poke(scheduler, new Set());
  poke(MediaQueryList.prototype, new Set());
  poke(Navigator.prototype, new Set());
  poke(Scheduler.prototype, new Set());
  poke(navigator.plugins, new Set());
  poke(navigator.mimeTypes, new Set());
  poke(performance, new Set());
  poke(crypto, new Set());
  assert_equals(innerWidth, 1280);
}, 'every member with garbage arguments');

test(function() {
  for (const value of [Number.MAX_SAFE_INTEGER, -1, NaN, Infinity, 2147483648, 4294967296, 1e300]) {
    clearTimeout(setTimeout(() => {}, value));
    clearInterval(setInterval(() => {}, value));
    cancelIdleCallback(requestIdleCallback(() => {}, {timeout: value}));
    cancelAnimationFrame(value);
    cancelIdleCallback(value);
    clearTimeout(value);
    scrollTo(value, value);
    scrollBy(value, value);
    moveTo(value, value);
    resizeTo(value, value);
  }
  assert_equals(matchMedia('('.repeat(5000)).matches, false);
  assert_equals(typeof matchMedia('(min-width:' + '9'.repeat(5000) + 'px)').matches, 'boolean');
  assert_throws_dom('SyntaxError', () => postMessage(1, '\u0000://'));
  const cycle = {}; cycle.self = cycle;
  postMessage(cycle, '*');
  assert_throws_dom('DataCloneError', () => postMessage(document, '*'));
  assert_throws_js(TypeError, () => postMessage(1, {transfer: 5}));
  assert_equals(atob('A'.repeat(4000)).length, 3000);
  assert_equals(btoa('ÿ'.repeat(3000)).length, 4000);
  for (const name of ['', '_blank', '_BLANK', '\u0000', 'x'.repeat(100000)]) assert_equals(open('', name), null, JSON.stringify(name.slice(0, 8)));
  name = 'x'.repeat(100000);
  assert_equals(window.name.length, 100000);
  name = '';
  status = '\ud800';
}, 'extreme numbers and strings');

promise_test(async function(t) {
  const results = await Promise.allSettled([
    scheduler.postTask(() => 1, {delay: Number.MAX_SAFE_INTEGER, signal: AbortSignal.abort()}),
    scheduler.postTask(() => 2, {delay: -1}),
    scheduler.postTask(() => 3, {delay: 1e30}),
    scheduler.postTask(() => 4, {signal: 5}),
    scheduler.postTask(() => { throw 5; }),
    scheduler.postTask(() => { return {then(a, b) { b(6); }}; }),
  ]);
  assert_array_equals(results.map((r) => r.status), ['rejected', 'rejected', 'rejected', 'rejected', 'rejected', 'rejected']);
  assert_equals(results[4].reason, 5);
  assert_equals(results[5].reason, 6);
}, 'scheduler options out of range');

promise_test(async function() {
  // Scripts that keep the loop busy still end: many frames, many tasks.
  let frames = 0, tasks = 0, stop = false;
  (function frame() { if (!stop && ++frames < 100) requestAnimationFrame(frame); })();
  (function task() { if (!stop && ++tasks < 1000) setTimeout(task, 0); })();
  (function micro() { if (!stop && ++tasks < 2000) queueMicrotask(micro); })();
  await new Promise((r) => setTimeout(r, 2000));
  stop = true;
  assert_greater_than(frames, 50);
}, 'busy loops of frames and tasks');
