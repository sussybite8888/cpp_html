// Hand-ported from web-platform-tests/wpt dom/abort/event.any.js, abort-signal-any.any.js, timeout.any.js, AbortSignal.any.js (throwIfAborted, reason) at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var c = new AbortController();
  assert_true(c instanceof AbortController);
  var s = c.signal;
  assert_true(s instanceof AbortSignal); assert_true(s instanceof EventTarget);
  assert_equals(c.signal, s, 'SameObject');
  assert_false(s.aborted);
  assert_equals(s.reason, undefined);
  s.throwIfAborted();
  assert_throws_js(TypeError, function() { new AbortSignal(); });
  assert_throws_js(TypeError, function() { AbortController(); });
}, 'AbortController and AbortSignal basics');

test(function() {
  var c = new AbortController(), s = c.signal, events = [];
  s.addEventListener('abort', function(e) { events.push(e); });
  s.onabort = function(e) { events.push('handler:' + (e.target === s)); };
  c.abort();
  assert_true(s.aborted);
  assert_true(s.reason instanceof DOMException);
  assert_equals(s.reason.name, 'AbortError');
  assert_equals(s.reason.code, DOMException.ABORT_ERR);
  assert_equals(events.length, 2);
  assert_true(events[0] instanceof Event);
  assert_equals(events[0].type, 'abort'); assert_false(events[0].bubbles); assert_false(events[0].cancelable);
  assert_true(events[0].isTrusted);
  assert_equals(events[1], 'handler:true');
  c.abort();
  assert_equals(events.length, 2, 'abort is idempotent');
  assert_throws_exactly(s.reason, function() { s.throwIfAborted(); });
}, 'abort fires the event once and sets the default reason');

test(function() {
  var c = new AbortController();
  var reason = {why: 'because'};
  c.abort(reason);
  assert_equals(c.signal.reason, reason);
  assert_throws_exactly(reason, function() { c.signal.throwIfAborted(); });
  var c2 = new AbortController(); c2.abort(undefined);
  assert_equals(c2.signal.reason.name, 'AbortError', 'undefined means the default reason');
  var c3 = new AbortController(); c3.abort(null);
  assert_equals(c3.signal.reason, null);
  var c4 = new AbortController(); c4.abort(0);
  assert_equals(c4.signal.reason, 0);
}, 'abort(reason)');

test(function() {
  var s = AbortSignal.abort();
  assert_true(s.aborted); assert_equals(s.reason.name, 'AbortError');
  var r = new Error('custom');
  assert_equals(AbortSignal.abort(r).reason, r);
  var called = false;
  s.addEventListener('abort', function() { called = true; });
  assert_false(called, 'an already aborted signal does not fire later');
  assert_not_equals(AbortSignal.abort(), AbortSignal.abort());
}, 'AbortSignal.abort()');

test(function() {
  var a = new AbortController(), b = new AbortController();
  var any = AbortSignal.any([a.signal, b.signal]);
  assert_true(any instanceof AbortSignal);
  assert_false(any.aborted);
  var n = 0;
  any.addEventListener('abort', function() { n++; });
  b.abort('bee');
  assert_true(any.aborted); assert_equals(any.reason, 'bee'); assert_equals(n, 1);
  a.abort('ay');
  assert_equals(any.reason, 'bee', 'the first abort wins');
  var pre = new AbortController(); pre.abort('early');
  var any2 = AbortSignal.any([new AbortController().signal, pre.signal]);
  assert_true(any2.aborted); assert_equals(any2.reason, 'early');
  assert_false(AbortSignal.any([]).aborted);
  assert_throws_js(TypeError, function() { AbortSignal.any([1]); });
  assert_throws_js(TypeError, function() { AbortSignal.any(); });
  var chained = AbortSignal.any([any]);
  assert_true(chained.aborted); assert_equals(chained.reason, 'bee');
}, 'AbortSignal.any()');

async_test(function(t) {
  var s = AbortSignal.timeout(20);
  assert_false(s.aborted);
  s.addEventListener('abort', t.step_func_done(function() {
    assert_true(s.aborted);
    assert_equals(s.reason.name, 'TimeoutError');
    assert_equals(s.reason.code, DOMException.TIMEOUT_ERR);
  }));
}, 'AbortSignal.timeout()');

test(function() {
  assert_throws_js(TypeError, function() { AbortSignal.timeout(-1); }, 'unsigned long long conversion: EnforceRange');
  assert_throws_js(TypeError, function() { AbortSignal.timeout(); });
  var d = Object.getOwnPropertyDescriptor(AbortSignal.prototype, 'aborted');
  assert_equals(typeof d.get, 'function'); assert_equals(d.set, undefined);
  assert_equals(typeof AbortSignal.abort, 'function'); assert_equals(AbortSignal.abort.length, 0);
}, 'AbortSignal.timeout argument and interface shape');
