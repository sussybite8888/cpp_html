// Hand-ported from web-platform-tests/wpt dom/events/Event-constructors.any.js, Event-defaultPrevented.html, Event-initEvent.html, Event-isTrusted.any.js, Event-timestamp-safe-resolution.html, Event-subclasses-constructors.html, CustomEvent.html, Event-type.html at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  assert_throws_js(TypeError, function() { new Event(); });
  assert_throws_js(TypeError, function() { Event('foo'); });
  var ev = new Event('foo');
  assert_equals(ev.type, 'foo');
  assert_false(ev.bubbles); assert_false(ev.cancelable); assert_false(ev.composed);
  assert_equals(ev.target, null); assert_equals(ev.currentTarget, null); assert_equals(ev.srcElement, null);
  assert_equals(ev.eventPhase, Event.NONE);
  assert_false(ev.defaultPrevented); assert_false(ev.isTrusted);
  assert_false(ev.cancelBubble); assert_true(ev.returnValue);
  assert_equals(ev.composedPath().length, 0);
  assert_equals(new Event(undefined).type, 'undefined');
  assert_equals(new Event(null).type, 'null');
  assert_equals(new Event('').type, '');
  assert_equals(new Event('a', undefined).type, 'a');
  assert_equals(new Event('a', null).type, 'a');
  assert_throws_js(TypeError, function() { new Event('a', 1); });
  assert_throws_js(TypeError, function() { new Event('a', 'str'); });
}, 'Event constructor arguments');

test(function() {
  var ev = new Event('x', {bubbles: true, cancelable: true, composed: true});
  assert_true(ev.bubbles); assert_true(ev.cancelable); assert_true(ev.composed);
  ev = new Event('x', {bubbles: 1, cancelable: 'yes', composed: {}});
  assert_true(ev.bubbles); assert_true(ev.cancelable); assert_true(ev.composed);
  ev = new Event('x', {bubbles: 0, cancelable: '', composed: null});
  assert_false(ev.bubbles); assert_false(ev.cancelable); assert_false(ev.composed);
  ev = new Event('x', {bubbles: undefined});
  assert_false(ev.bubbles);
  var order = [];
  new Event('x', {get bubbles() { order.push('bubbles'); }, get composed() { order.push('composed'); },
                  get cancelable() { order.push('cancelable'); }});
  assert_array_equals(order, ['bubbles', 'cancelable', 'composed'], 'dictionary members are read in lexicographic order');
  assert_throws_js(Error, function() { new Event('x', {get bubbles() { throw new Error('g'); }}); });
}, 'EventInit dictionary conversion');

test(function() {
  var ev = new Event('a');
  assert_equals(Event.NONE, 0); assert_equals(Event.CAPTURING_PHASE, 1); assert_equals(Event.AT_TARGET, 2);
  assert_equals(Event.BUBBLING_PHASE, 3); assert_equals(ev.NONE, 0); assert_equals(ev.BUBBLING_PHASE, 3);
  var ts = ev.timeStamp;
  assert_equals(typeof ts, 'number');
  assert_true(ts >= 0);
  assert_true(ts < 1e7, 'timeStamp is a DOMHighResTimeStamp relative to the time origin');
  assert_throws_js(TypeError, function() { Object.getOwnPropertyDescriptor(Event.prototype, 'type').get.call({}); });
  assert_equals(Object.getOwnPropertyDescriptor(Event.prototype, 'isTrusted'), undefined, 'isTrusted is an unforgeable own property');
  var d = Object.getOwnPropertyDescriptor(ev, 'isTrusted');
  assert_false(d.configurable); assert_true(d.enumerable); assert_equals(d.set, undefined);
}, 'Event constants, timeStamp and isTrusted');

test(function() {
  var ev = new Event('a', {cancelable: true});
  ev.preventDefault();
  assert_true(ev.defaultPrevented); assert_false(ev.returnValue);
  var nc = new Event('b'); nc.preventDefault(); assert_false(nc.defaultPrevented);
  var ev2 = new Event('c', {cancelable: true});
  ev2.returnValue = false;
  assert_true(ev2.defaultPrevented, 'returnValue = false cancels');
  ev2.returnValue = true;
  assert_true(ev2.defaultPrevented, 'returnValue = true does not uncancel');
  var ev3 = new Event('d'); ev3.cancelBubble = true; assert_true(ev3.cancelBubble);
  ev3.cancelBubble = false; assert_true(ev3.cancelBubble, 'cancelBubble cannot be unset');
}, 'preventDefault, returnValue and cancelBubble');

test(function() {
  var ev = new Event('first');
  ev.initEvent('second', true, true);
  assert_equals(ev.type, 'second'); assert_true(ev.bubbles); assert_true(ev.cancelable);
  ev.initEvent('third');
  assert_equals(ev.type, 'third'); assert_false(ev.bubbles); assert_false(ev.cancelable);
  assert_throws_js(TypeError, function() { ev.initEvent(); });
  ev.preventDefault();
  var c = new Event('x', {cancelable: true}); c.preventDefault(); c.initEvent('y', false, true);
  assert_false(c.defaultPrevented, 'initEvent resets the canceled flag');
  var t = new EventTarget();
  var inside = new Event('z');
  t.addEventListener('z', function() { inside.initEvent('changed', true, true); });
  t.dispatchEvent(inside);
  assert_equals(inside.type, 'z', 'initEvent is a no-op while dispatching');
}, 'initEvent');

test(function() {
  var ev = new CustomEvent('c');
  assert_equals(ev.detail, null);
  assert_true(ev instanceof Event);
  var d = {a: 1};
  assert_equals(new CustomEvent('c', {detail: d}).detail, d);
  assert_equals(new CustomEvent('c', {detail: 5}).detail, 5);
  assert_equals(new CustomEvent('c', {detail: undefined}).detail, null);
  assert_equals(new CustomEvent('c', {detail: null}).detail, null);
  assert_true(new CustomEvent('c', {bubbles: true}).bubbles);
  assert_throws_js(TypeError, function() { new CustomEvent(); });
  ev.initCustomEvent('n', true, true, 'det');
  assert_equals(ev.type, 'n'); assert_equals(ev.detail, 'det'); assert_true(ev.bubbles);
  ev.initCustomEvent('m');
  assert_equals(ev.detail, null);
}, 'CustomEvent');
