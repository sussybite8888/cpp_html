// High Resolution Time, User Timing, Performance Timeline observers, Navigation and Paint Timing. Error texts and shapes
// are Chrome's (tests/probes/webapi-observers-perf/perf.js).
const frames = async (n = 3) => { for (let i = 0; i < n; i++) await new Promise((r) => requestAnimationFrame(r)); };
const message = (fn) => { try { fn(); } catch (e) { return e.name + ': ' + e.message; } return 'no error'; };

test(() => {
  assert_equals(typeof performance.now(), 'number');
  assert_true(performance.now() >= 0);
  assert_true(performance.timeOrigin > 1e12, 'epoch milliseconds');
  assert_equals(Object.prototype.toString.call(performance), '[object Performance]');
  assert_true(performance instanceof EventTarget);
  assert_equals(performance, window.performance);
  const a = performance.now(), b = performance.now();
  assert_true(b >= a);
  assert_equals(Math.round(a * 10) / 10, a, '0.1 ms resolution');
  assert_array_equals(Object.keys(performance.toJSON()).sort(), ['navigation', 'timeOrigin', 'timing']);
  assert_equals(typeof performance.memory.usedJSHeapSize, 'number');
}, 'Performance basics');

test(() => {
  performance.clearMarks(); performance.clearMeasures();
  const m = performance.mark('m1', {detail: {a: [1, 2]}, startTime: 5});
  assert_true(m instanceof PerformanceMark && m instanceof PerformanceEntry);
  assert_equals(m.name, 'm1'); assert_equals(m.entryType, 'mark'); assert_equals(m.startTime, 5); assert_equals(m.duration, 0);
  assert_equals(JSON.stringify(m.detail), '{"a":[1,2]}');
  assert_equals(m.detail, m.detail, 'detail is one object');
  assert_equals(performance.mark('m2').detail, null);
  const made = new PerformanceMark('x', {startTime: 7, detail: 'd'});
  assert_equals(made.startTime, 7); assert_equals(made.detail, 'd');
  assert_equals(performance.getEntriesByName('x').length, 0, 'the constructor does not queue an entry');
  assert_equals(message(() => performance.mark('neg', {startTime: -1})), "TypeError: Failed to execute 'mark' on 'Performance': 'neg' cannot have a negative start time.");
  assert_equals(message(() => performance.mark('navigationStart')), "SyntaxError: Failed to execute 'mark' on 'Performance': 'navigationStart' is part of the PerformanceTiming interface, and cannot be used as a mark name.");
  assert_throws_js(TypeError, () => new PerformanceEntry());
  assert_throws_dom('DataCloneError', () => performance.mark('s', {detail: () => {}}), 'detail is cloned: a function cannot be');
}, 'mark() and the PerformanceMark constructor');

test(() => {
  performance.clearMarks(); performance.clearMeasures();
  performance.mark('a', {startTime: 10}); performance.mark('b', {startTime: 30});
  let m = performance.measure('ab', 'a', 'b');
  assert_equals(m.entryType, 'measure'); assert_equals(m.startTime, 10); assert_equals(m.duration, 20); assert_equals(m.detail, null);
  m = performance.measure('opts', {start: 'a', end: 'b', detail: {k: 1}});
  assert_equals(m.duration, 20); assert_equals(m.detail.k, 1);
  m = performance.measure('sd', {start: 4, duration: 6});
  assert_equals(m.startTime, 4); assert_equals(m.duration, 6);
  m = performance.measure('ed', {end: 'b', duration: 5});
  assert_equals(m.startTime, 25);
  assert_equals(performance.measure('all').startTime, 0);
  assert_equals(performance.measure('nav', 'navigationStart').startTime, 0);
  assert_equals(message(() => performance.measure('x', 'nope')), "SyntaxError: Failed to execute 'measure' on 'Performance': The mark 'nope' does not exist.");
  assert_equals(message(() => performance.measure('x', {duration: 1})), "TypeError: Failed to execute 'measure' on 'Performance': If a non-empty PerformanceMeasureOptions object was passed, at least one of its 'start' or 'end' properties must be present.");
  assert_equals(message(() => performance.measure('x', {start: 1}, 'b')), "TypeError: Failed to execute 'measure' on 'Performance': If a non-empty PerformanceMeasureOptions object was passed, |end_mark| must not be passed.");
  assert_equals(message(() => performance.measure('x', {start: 1, end: 2, duration: 3})), "TypeError: Failed to execute 'measure' on 'Performance': If a non-empty PerformanceMeasureOptions object was passed, it must not have all of its 'start', 'duration', and 'end' properties defined");
  assert_equals(message(() => performance.measure('neg', {start: -2})), "TypeError: Failed to execute 'measure' on 'Performance': 'neg' cannot have a negative time stamp.");
}, 'measure()');

test(() => {
  performance.clearMarks(); performance.clearMeasures();
  performance.mark('p', {startTime: 3}); performance.mark('q', {startTime: 1}); performance.mark('p', {startTime: 2});
  performance.measure('mm', {start: 0, end: 1});
  const all = performance.getEntries();
  assert_equals(all[0].entryType, 'navigation');
  const starts = all.map((e) => e.startTime);
  assert_array_equals(starts, starts.slice().sort((a, b) => a - b), 'sorted by startTime');
  assert_equals(performance.getEntriesByName('p').length, 2);
  assert_equals(performance.getEntriesByName('p', 'measure').length, 0);
  assert_equals(performance.getEntriesByType('mark').length, 3);
  assert_equals(performance.getEntriesByType('unknown').length, 0);
  assert_equals(performance.getEntriesByType('mark')[0], performance.getEntriesByType('mark')[0], 'the same entry objects');
  performance.clearMarks('p');
  assert_equals(performance.getEntriesByType('mark').length, 1);
  performance.clearMarks(); performance.clearMeasures();
  assert_equals(performance.getEntries().length, 1 + performance.getEntriesByType('paint').length + performance.getEntriesByType('resource').length);
}, 'the timeline: ordering, filters and clearing');

promise_test(async (t) => {
  performance.clearMarks(); performance.clearMeasures();
  performance.mark('before');
  const batches = [];
  const o = new PerformanceObserver((list, observer, options) => batches.push({names: list.getEntries().map((e) => e.name), observer, options, list}));
  t.add_cleanup(() => o.disconnect());
  o.observe({type: 'mark', buffered: true});
  assert_equals(batches.length, 0, 'delivered by a task');
  performance.mark('after');
  performance.measure('ignored');
  await new Promise((r) => setTimeout(r, 0));
  assert_equals(batches.length, 1);
  assert_array_equals(batches[0].names, ['before', 'after']);
  assert_equals(batches[0].observer, o);
  assert_equals(JSON.stringify(batches[0].options), '{}');
  assert_true(batches[0].list instanceof PerformanceObserverEntryList);
  assert_equals(batches[0].list.getEntriesByType('mark').length, 2);
  assert_equals(batches[0].list.getEntriesByName('after').length, 1);
  performance.mark('taken');
  assert_equals(o.takeRecords().length, 1);
  await new Promise((r) => setTimeout(r, 0));
  assert_equals(batches.length, 1, 'taken records are not delivered again');
}, 'PerformanceObserver: buffered, delivery and takeRecords');

promise_test(async (t) => {
  const seen = [];
  const o = new PerformanceObserver((list) => seen.push(...list.getEntries().map((e) => e.name)));
  t.add_cleanup(() => o.disconnect());
  o.observe({entryTypes: ['measure', 'mark', 'bogus']});
  performance.mark('q1', {startTime: 5});
  performance.measure('q2', {start: 0, end: 1});
  await new Promise((r) => setTimeout(r, 0));
  assert_array_equals(seen, ['q2', 'q1'], 'sorted by start time: the measure starts at 0');
  o.disconnect();
  performance.mark('q3');
  await new Promise((r) => setTimeout(r, 0));
  assert_equals(seen.length, 2);
}, 'PerformanceObserver: entryTypes and disconnect');

test(() => {
  const o = new PerformanceObserver(() => {});
  assert_equals(message(() => o.observe({entryTypes: ['mark'], type: 'mark'})), "TypeError: Failed to execute 'observe' on 'PerformanceObserver': An observe() call must not include both entryTypes and type arguments.");
  assert_equals(message(() => o.observe({})), "TypeError: Failed to execute 'observe' on 'PerformanceObserver': An observe() call must include either entryTypes or type arguments.");
  o.observe({type: 'mark'});
  assert_equals(message(() => o.observe({entryTypes: ['mark']})), "InvalidModificationError: Failed to execute 'observe' on 'PerformanceObserver': This PerformanceObserver has performed observe({type:...}, therefore it cannot perform observe({entryTypes:...})");
  o.disconnect();
  o.observe({type: 'bogus'});  // unsupported: ignored with a console warning
  assert_throws_js(TypeError, () => new PerformanceObserver());
  assert_array_equals(PerformanceObserver.supportedEntryTypes, ['mark', 'measure', 'navigation', 'paint', 'resource']);
  assert_true(Object.isFrozen(PerformanceObserver.supportedEntryTypes));
}, 'PerformanceObserver errors and supportedEntryTypes');

test(() => {
  const nav = performance.getEntriesByType('navigation');
  assert_equals(nav.length, 1);
  const e = nav[0];
  assert_true(e instanceof PerformanceNavigationTiming && e instanceof PerformanceResourceTiming);
  assert_equals(e.entryType, 'navigation'); assert_equals(e.startTime, 0); assert_equals(e.initiatorType, 'navigation');
  assert_equals(e.type, 'navigate'); assert_equals(e.redirectCount, 0);
  assert_equals(e.name, document.URL);
  for (const k of ['domInteractive', 'domContentLoadedEventStart', 'domContentLoadedEventEnd', 'domComplete', 'loadEventStart', 'loadEventEnd', 'responseEnd', 'fetchStart', 'unloadEventStart'])
    assert_equals(typeof e[k], 'number', k);
  assert_true(e.domInteractive <= e.domContentLoadedEventStart && e.domContentLoadedEventEnd <= e.domComplete);
  assert_true(e.loadEventStart <= e.loadEventEnd);
  assert_equals(e.duration, e.loadEventEnd);
  assert_equals(performance.getEntriesByType('navigation')[0], e);
  assert_equals(performance.getEntriesByName(document.URL)[0], e);
  const json = e.toJSON();
  assert_equals(json.entryType, 'navigation');
  assert_true('loadEventEnd' in json && 'initiatorType' in json && 'transferSize' in json);
  assert_throws_js(TypeError, () => new PerformanceNavigationTiming());
}, 'the navigation entry');

test(() => {
  const t = performance.timing, n = performance.navigation;
  assert_equals(t, performance.timing, '[SameObject]');
  assert_equals(t.navigationStart, Math.floor(performance.timeOrigin));
  assert_equals(Object.keys(Object.getPrototypeOf(t)).length >= 21 || Object.getOwnPropertyNames(PerformanceTiming.prototype).length >= 21, true);
  assert_true(t.loadEventEnd === 0 || t.loadEventEnd >= t.navigationStart);
  assert_equals(n.type, 0); assert_equals(n.redirectCount, 0);
  assert_equals(PerformanceNavigation.TYPE_RELOAD, 1);
  assert_equals(typeof t.toJSON().navigationStart, 'number');
}, 'legacy performance.timing and performance.navigation');

promise_test(async (t) => {
  const seen = [];
  const o = new PerformanceObserver((list) => seen.push(...list.getEntries()));
  t.add_cleanup(() => o.disconnect());
  o.observe({type: 'paint', buffered: true});
  const el = document.createElement('p');
  el.textContent = 'paint me';
  document.body.appendChild(el);
  t.add_cleanup(() => el.remove());
  await frames(4);
  const names = performance.getEntriesByType('paint').map((e) => e.name);
  assert_true(names.includes('first-paint') && names.includes('first-contentful-paint'), 'paint entries: ' + names);
  const fcp = performance.getEntriesByName('first-contentful-paint')[0];
  assert_true(fcp instanceof PerformancePaintTiming);
  assert_equals(fcp.entryType, 'paint'); assert_equals(fcp.duration, 0);
  assert_true(fcp.startTime > 0 || fcp.startTime === 0);
  assert_equals(fcp.paintTime, fcp.startTime);
  assert_equals(performance.getEntriesByType('paint').filter((e) => e.name === 'first-paint').length, 1, 'once');
}, 'paint timing');

test(() => {
  performance.setResourceTimingBufferSize(300);
  performance.clearResourceTimings();
  assert_equals(typeof performance.onresourcetimingbufferfull, 'object');
  const fn = () => {};
  performance.onresourcetimingbufferfull = fn;
  assert_equals(performance.onresourcetimingbufferfull, fn);
  performance.onresourcetimingbufferfull = null;
  assert_equals(performance.getEntriesByType('resource').length, 0);
  assert_equals(Object.getOwnPropertyNames(PerformanceResourceTiming.prototype).includes('transferSize'), true);
}, 'resource timing buffer controls');
