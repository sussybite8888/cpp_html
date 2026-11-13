// The console namespace (Console Standard): shape and behavior visible to script. The printed text is checked by
// src/webapi/test/console_test.cpp (counters, timers, groups) and by hand against Chrome's format.
const methods = ['assert', 'clear', 'debug', 'error', 'info', 'log', 'table', 'trace', 'warn', 'dir', 'dirxml', 'count', 'countReset',
                 'group', 'groupCollapsed', 'groupEnd', 'time', 'timeLog', 'timeEnd'];

test(() => {
  assert_equals(typeof console, 'object');
  assert_equals(Object.prototype.toString.call(console), '[object console]');
  assert_equals(Object.getPrototypeOf(console), Object.prototype);
  for (const m of methods) {
    assert_equals(typeof console[m], 'function', m);
    const d = Object.getOwnPropertyDescriptor(console, m);
    assert_true(d.writable && d.enumerable && d.configurable, m + ' descriptor');
  }
  assert_equals(console.log.length, 0);
  assert_equals(console.assert.length, 0);
  assert_equals(console.table.length, 0);
  assert_equals(console.group.name, 'group');
  assert_throws_js(TypeError, () => new console.log());
}, 'namespace shape');

test(() => {
  const circular = {name: 'c'}; circular.self = circular;
  const values = [undefined, null, true, 1, -0, 1.5e300, NaN, 10n, 'text', Symbol('s'), () => {}, function named() {}, class K {}, [1, [2, [3, [4]]]],
    {a: 1, b: {c: {d: {e: 1}}}}, new Error('boom'), new Date(0), /re/g, new Map([[1, 2]]), new Set([1]), circular, new Uint8Array(3), Promise.resolve(1),
    document.body, document, window, Object.create(null), new Proxy({}, {}), {get throws() { throw new Error('getter'); }}, new Array(200).fill(0)];
  for (const m of ['log', 'info', 'debug', 'warn', 'error', 'dir', 'dirxml', 'trace']) {
    assert_equals(console[m](...values), undefined, m);
    assert_equals(console[m](), undefined);
  }
  console.log('%s is %d years and %i, %f, %o %O %c styled %% %x', 'Bob', 42.9, 42.9, '1.5', {a: 1}, [1], 'color:red', 'extra');
  console.log('%s', Symbol('x'), {toString() { throw new Error('no'); }});
  console.log('100%');
  console.log('%');
  console.table([{a: 1, b: 2}, {a: 3, c: 4}]);
  console.table([[1, 2], [3, 4]], ['0']);
  console.table(5);
  console.table('text');
  console.table({x: {y: 1}, z: 2});
  console.table();
}, 'logging methods take any values and never throw');

test(() => {
  console.assert(true, 'not printed');
  console.assert(false, 'printed %s', 'with format');
  console.assert();
  console.count(); console.count('x'); console.countReset('x'); console.countReset('never');
  console.group('outer'); console.groupCollapsed('inner'); console.log('deep'); console.groupEnd(); console.groupEnd(); console.groupEnd();
  console.time(); console.time('t'); console.time('t'); console.timeLog('t', 'more'); console.timeEnd('t'); console.timeEnd('t'); console.timeEnd();
  console.timeLog('missing');
  console.clear();
}, 'counting, grouping and timing methods');

test(() => {
  const original = console.log;
  console.log = 5;
  assert_equals(console.log, 5);
  console.log = original;
  assert_equals(window.console, console);
  assert_equals(Object.getOwnPropertyDescriptor(window, 'console').enumerable, false);
}, 'console is replaceable like any property');
