// Hand-ported from web-platform-tests/wpt dom/events/EventTarget-dispatchEvent.html, EventTarget-addEventListener.any.js, EventTarget-removeEventListener.html, EventTarget-constructible.any.js, Event-dispatch-multiple-stopPropagation.html, Event-stopPropagation-cancel-bubbling.html, Event-dispatch-redispatch.html, Event-dispatch-reenter.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var t = new EventTarget();
  assert_true(t instanceof EventTarget);
  assert_throws_js(TypeError, function() { EventTarget.prototype.addEventListener.call({}, 'a', function() {}); });
  var calls = [];
  var l = function(e) { calls.push([this === t, e.target === t, e.currentTarget === t, e.eventPhase]); };
  t.addEventListener('x', l);
  t.addEventListener('x', l);
  assert_true(t.dispatchEvent(new Event('x')));
  assert_equals(calls.length, 1, 'the same listener is added once');
  assert_array_equals(calls[0], [true, true, true, Event.AT_TARGET]);
  t.removeEventListener('x', l);
  t.dispatchEvent(new Event('x'));
  assert_equals(calls.length, 1);
  t.addEventListener('x', l, true);
  t.addEventListener('x', l, false);
  t.dispatchEvent(new Event('x'));
  assert_equals(calls.length, 3, 'capture and non-capture listeners are distinct');
  t.removeEventListener('x', l, {capture: true});
  t.dispatchEvent(new Event('x'));
  assert_equals(calls.length, 4);
}, 'EventTarget add/remove/dispatch basics');

test(function() {
  var t = new EventTarget();
  assert_throws_js(TypeError, function() { t.dispatchEvent(); });
  assert_throws_js(TypeError, function() { t.dispatchEvent(null); });
  assert_throws_js(TypeError, function() { t.dispatchEvent({type: 'x'}); });
  assert_throws_dom('InvalidStateError', function() { t.dispatchEvent(new Event('')); t.dispatchEvent((function() { var e = document.createEvent('Event'); return e; })()); },
                    'an event that was not initialized has the initialized flag unset');
  var ev = new Event('x');
  t.addEventListener('x', function() { assert_throws_dom('InvalidStateError', function() { t.dispatchEvent(ev); }); });
  t.dispatchEvent(ev);
  assert_equals(ev.eventPhase, Event.NONE, 'after dispatch');
  assert_equals(ev.currentTarget, null);
  assert_equals(ev.target, t, 'target stays set after dispatch');
}, 'dispatchEvent errors');

test(function() {
  var t = new EventTarget();
  var r = [];
  t.addEventListener('x', function(e) { r.push('a'); e.stopImmediatePropagation(); });
  t.addEventListener('x', function(e) { r.push('b'); });
  t.dispatchEvent(new Event('x'));
  assert_array_equals(r, ['a']);
  var ev = new Event('y', {cancelable: true});
  t.addEventListener('y', function(e) { e.preventDefault(); });
  assert_false(t.dispatchEvent(ev), 'dispatchEvent returns false when canceled');
  assert_true(t.dispatchEvent(new Event('y')), 'a non-cancelable event cannot be canceled');
}, 'stopImmediatePropagation and the return value of dispatchEvent');

test(function() {
  var t = new EventTarget(), log = [];
  var first = function() { log.push('first'); t.removeEventListener('x', second); };
  var second = function() { log.push('second'); };
  var third = function() { log.push('third'); };
  t.addEventListener('x', first); t.addEventListener('x', second); t.addEventListener('x', third);
  t.dispatchEvent(new Event('x'));
  assert_array_equals(log, ['first', 'third'], 'a listener removed during dispatch is not called');
  log = [];
  var adder = function() { log.push('adder'); t.addEventListener('y', late); };
  var late = function() { log.push('late'); };
  t.addEventListener('y', adder);
  t.dispatchEvent(new Event('y'));
  assert_array_equals(log, ['adder'], 'a listener added during dispatch of the same phase is not called');
  log = [];
  t.dispatchEvent(new Event('y'));
  assert_array_equals(log, ['adder', 'late']);
}, 'Listener list is cloned for dispatch');

test(function() {
  var t = new EventTarget(), n = 0;
  t.addEventListener('x', function() { n++; }, {once: true});
  t.dispatchEvent(new Event('x')); t.dispatchEvent(new Event('x'));
  assert_equals(n, 1);
  var seen;
  t.addEventListener('p', function(e) { e.preventDefault(); seen = e.defaultPrevented; }, {passive: true});
  t.dispatchEvent(new Event('p', {cancelable: true}));
  assert_false(seen, 'a passive listener cannot cancel');
  var ac = new AbortController(), m = 0;
  t.addEventListener('s', function() { m++; }, {signal: ac.signal});
  t.dispatchEvent(new Event('s')); ac.abort(); t.dispatchEvent(new Event('s'));
  assert_equals(m, 1, 'abort removes the listener');
  var dead = new AbortController(); dead.abort();
  t.addEventListener('s2', function() { m += 10; }, {signal: dead.signal});
  t.dispatchEvent(new Event('s2'));
  assert_equals(m, 1, 'an already aborted signal never adds the listener');
  assert_throws_js(TypeError, function() { t.addEventListener('q', function() {}, {signal: {}}); });
  assert_throws_js(TypeError, function() { t.addEventListener('q', function() {}, {signal: null}); });
}, 'AddEventListenerOptions: once, passive, signal');

test(function() {
  var t = new EventTarget(), log = [];
  var obj = {handleEvent: function(e) { log.push(['handleEvent', this === obj, e.type]); }};
  t.addEventListener('x', obj);
  t.dispatchEvent(new Event('x'));
  assert_array_equals(log[0], ['handleEvent', true, 'x']);
  var objLate = {};
  t.addEventListener('y', objLate);
  objLate.handleEvent = function() { log.push('late'); };
  t.dispatchEvent(new Event('y'));
  assert_equals(log[1], 'late', 'handleEvent is looked up at dispatch time');
  var fnWithHandle = function() { log.push('fn'); }; fnWithHandle.handleEvent = function() { log.push('wrong'); };
  t.addEventListener('z', fnWithHandle);
  t.dispatchEvent(new Event('z'));
  assert_equals(log[2], 'fn', 'callable objects are called directly');
  t.addEventListener('n', null); t.addEventListener('n', undefined);
  assert_throws_js(TypeError, function() { t.addEventListener('n', 5); });
  assert_throws_js(TypeError, function() { t.addEventListener('n', 'str'); });
  assert_throws_js(TypeError, function() { t.addEventListener('n'); });
}, 'EventListener callback interface: function or object with handleEvent');
