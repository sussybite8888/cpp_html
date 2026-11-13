// Untrusted input never crashes: observers that change themselves in their callbacks, targets that go away, many targets,
// hostile arguments and values.
setup({allow_uncaught_exception: true});
const frames = async (n = 3) => { for (let i = 0; i < n; i++) await new Promise((r) => requestAnimationFrame(r)); };
const message = (fn) => { try { fn(); } catch (e) { return e.name; } return 'ok'; };

promise_test(async (t) => {
  const host = document.createElement('div');
  host.style.cssText = 'position:absolute;left:0;top:0';
  document.body.appendChild(host);
  t.add_cleanup(() => host.remove());
  const els = [];
  for (let i = 0; i < 400; i++) { const d = document.createElement('div'); d.style.cssText = `height:${i % 7 + 1}px;width:${i % 13 + 1}px`; host.appendChild(d); els.push(d); }
  let calls = 0;
  const io = new IntersectionObserver((entries, observer) => {
    calls++;
    // Observing, unobserving and disconnecting inside the callback, and removing targets, must all be safe.
    for (const e of entries) { if (calls % 2) observer.unobserve(e.target); else e.target.remove(); }
    observer.observe(els[calls % els.length]);
    if (calls > 5) observer.disconnect();
  }, {threshold: [0, 0.5, 1]});
  const ro = new ResizeObserver((entries, observer) => {
    calls++;
    for (const e of entries) { if (calls % 3 === 0) observer.unobserve(e.target); if (calls % 5 === 0) e.target.remove(); }
    if (calls > 40) observer.disconnect();
  });
  els.forEach((e) => { io.observe(e); ro.observe(e); ro.observe(e, {box: 'border-box'}); ro.observe(e, {box: 'device-pixel-content-box'}); });
  await frames(5);
  els.forEach((e, i) => { e.style.width = (i + 20) + 'px'; });
  await frames(5);
  io.disconnect(); ro.disconnect();
  assert_true(calls > 0);
}, 'callbacks that change their own observers, and removed targets');

promise_test(async (t) => {
  // Targets of other documents, detached targets, targets in a frame that goes away.
  const frame = document.createElement('iframe');
  document.body.appendChild(frame);
  const inner = frame.contentDocument.createElement('div');
  frame.contentDocument.body.appendChild(inner);
  const seen = [];
  const io = new IntersectionObserver((l) => seen.push(l.length));
  const ro = new ResizeObserver((l) => seen.push(l.length));
  io.observe(inner); ro.observe(inner);
  const loose = document.createElement('div');
  io.observe(loose); ro.observe(loose);
  await frames(3);
  frame.remove();
  await frames(2);
  io.disconnect(); ro.disconnect();
  if (typeof gc === 'function') gc();
  assert_true(seen.length >= 0);
}, 'targets of other documents and of removed frames');

test(() => {
  const cb = () => {};
  const hostile = ['', ' ', 'px', '1e999px', '-1e999px', 'NaNpx', '9999999999999999999999px', '1px '.repeat(1000), '\u0000', '%', '1%%', '1 px'];
  for (const margin of hostile) { message(() => new IntersectionObserver(cb, {rootMargin: margin})); message(() => new IntersectionObserver(cb, {scrollMargin: margin})); }
  const thresholds = Array.from({length: 5000}, (_, i) => (i * 7919 % 5000) / 5000);
  const o = new IntersectionObserver(cb, {threshold: thresholds});
  assert_equals(o.thresholds.length, 5000);
  assert_true(o.thresholds.every((v, i, a) => i === 0 || a[i - 1] <= v), 'sorted');
  assert_equals(message(() => new IntersectionObserver(cb, {threshold: [0, 1, 2]})), 'RangeError');
  assert_equals(message(() => new IntersectionObserver(cb, {threshold: 'x'})), 'TypeError');
  message(() => new IntersectionObserver(cb, {delay: 1e30, trackVisibility: true}));
  for (const bad of [null, undefined, 0, 'a', {}, [], Symbol(), document, window]) {
    message(() => o.observe(bad)); message(() => o.unobserve(bad)); message(() => new ResizeObserver(cb).observe(bad));
    message(() => new ResizeObserver(cb).observe(document.body, bad));
  }
  const throwing = {get box() { throw new Error('getter'); }};
  assert_equals(message(() => new ResizeObserver(cb).observe(document.body, throwing)), 'Error');
  o.disconnect(); o.disconnect(); o.takeRecords(); o.unobserve(document.body);
}, 'hostile arguments');

test(() => {
  // Marks and measures: many entries, odd names and times, huge details.
  performance.clearMarks(); performance.clearMeasures();
  for (let i = 0; i < 2000; i++) performance.mark('m' + (i % 50), {startTime: i % 97});
  for (let i = 0; i < 200; i++) performance.measure('d' + i, 'm' + (i % 50), 'm' + ((i * 7) % 50));
  assert_equals(performance.getEntriesByType('mark').length, 2000);
  assert_equals(performance.getEntriesByName('m3').length, 40);
  const starts = performance.getEntries().map((e) => e.startTime);
  assert_array_equals(starts, starts.slice().sort((a, b) => a - b));
  for (const name of ['', '\u0000', 'a'.repeat(100000), '\ud800', 'navigationStart ']) message(() => performance.mark(name));
  for (const t of [NaN, Infinity, -Infinity, 1e308, -0, 5e-324]) message(() => performance.mark('t', {startTime: t}));
  const nested = {}; let cursor = nested; for (let i = 0; i < 200; i++) { cursor.n = {}; cursor = cursor.n; }
  message(() => performance.mark('deep', {detail: nested}));
  const cyclic = {}; cyclic.self = cyclic;
  assert_equals(message(() => performance.mark('cyc', {detail: cyclic})), 'ok', 'structured clone keeps cycles');
  for (const arg of [undefined, null, 0, -1, NaN, 'x', {}, {start: 'x'}, {start: NaN}, {end: Infinity}, {start: {}}]) message(() => performance.measure('hostile', arg));
  performance.setResourceTimingBufferSize(0);
  performance.setResourceTimingBufferSize(4294967295);
  performance.clearResourceTimings();
  performance.clearMarks(); performance.clearMeasures();
  const o = new PerformanceObserver(() => {});
  for (const init of [{}, {type: ''}, {type: 'mark', entryTypes: []}, {entryTypes: []}, {entryTypes: 'mark'}, {type: 5}, {entryTypes: [1, null, {}]}, null, undefined, 5]) message(() => o.observe(init));
  o.disconnect(); o.takeRecords();
  for (let i = 0; i < 300; i++) { const x = new PerformanceObserver(() => {}); x.observe({type: 'mark'}); if (i % 3) x.disconnect(); }
}, 'performance entries and observers over hostile values');

promise_test(async () => {
  // console and crypto over hostile values.
  const big = {}; for (let i = 0; i < 5000; i++) big['k' + i] = i;
  const deep = []; let c = deep; for (let i = 0; i < 5000; i++) { const n = []; c.push(n); c = n; }
  const proxy = new Proxy({}, {get() { throw new Error('trap'); }, ownKeys() { throw new Error('keys'); }});
  const getterObject = Object.defineProperty({}, 'x', {enumerable: true, get() { throw new Error('getter'); }});
  console.log(big, deep, proxy, getterObject, 'x'.repeat(100000), Symbol(), 5n, -0);
  console.log('%s %s %s %d %d %i %f %o %O', proxy, deep, big);
  console.table(big); console.table(deep); console.table(proxy);
  console.dir(proxy, null); console.assert(false, proxy);
  assert_equals(crypto.getRandomValues(new Uint32Array(16384)).length, 16384);
  for (const v of [null, undefined, 0, 'a', {}, [], new Float32Array(1), new ArrayBuffer(4), proxy]) message(() => crypto.getRandomValues(v));
  const digest = await crypto.subtle.digest('SHA-512', new Uint8Array(1 << 20));
  assert_equals(digest.byteLength, 64);
}, 'console and crypto over hostile values');
