// Hand-ported from web-platform-tests/wpt html/webappapis/ (MessageEvent, ErrorEvent, PopStateEvent, HashChangeEvent, PageTransitionEvent, PromiseRejectionEvent), websockets/CloseEvent, webstorage/StorageEvent, xhr/ProgressEvent at commit 02f5da61b96a03debc12e3c6d37614ac504fd2d2
// (WPT is not vendored: the assertions that apply to this engine are kept; page scaffolding is replaced by
// detached trees of plain DOM elements, so the file does not depend on the HTML element classes).
var NS = "urn:x-test";
function el(name) { return document.createElementNS(NS, name || "div"); }

test(function() {
  var e = new MessageEvent('message');
  assert_equals(e.data, null); assert_equals(e.origin, ''); assert_equals(e.lastEventId, ''); assert_equals(e.source, null);
  assert_array_equals(e.ports, []); assert_true(Object.isFrozen(e.ports), 'ports is a frozen array');
  var data = {a: 1};
  e = new MessageEvent('message', {data: data, origin: 'http://x', lastEventId: '7', bubbles: true});
  assert_equals(e.data, data); assert_equals(e.origin, 'http://x'); assert_equals(e.lastEventId, '7'); assert_true(e.bubbles);
  assert_equals(new MessageEvent('m', {data: undefined}).data, null);
  assert_equals(new MessageEvent('m', {data: 0}).data, 0);
  assert_throws_js(TypeError, function() { new MessageEvent('m', {source: {}}); });
  assert_throws_js(TypeError, function() { new MessageEvent('m', {ports: [1]}); });
  e.initMessageEvent('m2', true, false, 'd', 'o', 'l', null, []);
  assert_equals(e.type, 'm2'); assert_equals(e.data, 'd'); assert_equals(e.origin, 'o'); assert_equals(e.lastEventId, 'l');
}, 'MessageEvent');

test(function() {
  var e = new ErrorEvent('error');
  assert_equals(e.message, ''); assert_equals(e.filename, ''); assert_equals(e.lineno, 0); assert_equals(e.colno, 0); assert_equals(e.error, undefined);
  var err = new Error('boom');
  e = new ErrorEvent('error', {message: 'm', filename: 'f.js', lineno: 3, colno: 4, error: err});
  assert_equals(e.message, 'm'); assert_equals(e.filename, 'f.js'); assert_equals(e.lineno, 3); assert_equals(e.colno, 4); assert_equals(e.error, err);
  assert_equals(new ErrorEvent('e', {error: null}).error, null);
  assert_equals(new ErrorEvent('e', {error: 'str'}).error, 'str');
}, 'ErrorEvent');

test(function() {
  var e = new PopStateEvent('popstate');
  assert_equals(e.state, null); assert_false(e.hasUAVisualTransition);
  var s = {x: 1};
  assert_equals(new PopStateEvent('popstate', {state: s}).state, s);
  assert_equals(new PopStateEvent('popstate', {state: undefined}).state, null);
  e = new HashChangeEvent('hashchange', {oldURL: 'http://a/#1', newURL: 'http://a/#2'});
  assert_equals(e.oldURL, 'http://a/#1'); assert_equals(e.newURL, 'http://a/#2');
  assert_equals(new HashChangeEvent('hashchange').oldURL, '');
  assert_false(new PageTransitionEvent('pageshow').persisted);
  assert_true(new PageTransitionEvent('pageshow', {persisted: true}).persisted);
}, 'PopStateEvent, HashChangeEvent and PageTransitionEvent');

test(function() {
  var p = Promise.resolve();
  var e = new PromiseRejectionEvent('unhandledrejection', {promise: p, reason: 'why'});
  assert_equals(e.promise, p); assert_equals(e.reason, 'why');
  assert_throws_js(TypeError, function() { new PromiseRejectionEvent('x'); });
  assert_throws_js(TypeError, function() { new PromiseRejectionEvent('x', {}); }, 'promise is required');
  assert_equals(new PromiseRejectionEvent('x', {promise: p}).reason, undefined);
}, 'PromiseRejectionEvent');

test(function() {
  var e = new CloseEvent('close');
  assert_false(e.wasClean); assert_equals(e.code, 0); assert_equals(e.reason, '');
  e = new CloseEvent('close', {wasClean: true, code: 1000, reason: 'bye'});
  assert_true(e.wasClean); assert_equals(e.code, 1000); assert_equals(e.reason, 'bye');
  e = new ProgressEvent('progress', {lengthComputable: true, loaded: 5, total: 10});
  assert_true(e.lengthComputable); assert_equals(e.loaded, 5); assert_equals(e.total, 10);
  assert_equals(new ProgressEvent('progress').total, 0);
  assert_equals(new ProgressEvent('progress', {loaded: 2 ** 40}).loaded, 2 ** 40, 'unsigned long long keeps 40-bit values');
}, 'CloseEvent and ProgressEvent');

test(function() {
  var e = new StorageEvent('storage');
  assert_equals(e.key, null); assert_equals(e.oldValue, null); assert_equals(e.newValue, null); assert_equals(e.url, ''); assert_equals(e.storageArea, null);
  e = new StorageEvent('storage', {key: 'k', oldValue: 'o', newValue: 'n', url: 'http://u/'});
  assert_equals(e.key, 'k'); assert_equals(e.oldValue, 'o'); assert_equals(e.newValue, 'n'); assert_equals(e.url, 'http://u/');
  assert_throws_js(TypeError, function() { new StorageEvent('storage', {storageArea: {}}); });
  e.initStorageEvent('storage', true, false, 'k2', null, 'nv', 'http://v/', null);
  assert_equals(e.key, 'k2'); assert_equals(e.newValue, 'nv'); assert_equals(e.oldValue, null); assert_equals(e.url, 'http://v/');
}, 'StorageEvent');

test(function() {
  var names = ['Event', 'UIEvent', 'MouseEvent', 'KeyboardEvent', 'FocusEvent', 'WheelEvent', 'PointerEvent', 'CompositionEvent',
               'InputEvent', 'MessageEvent', 'ErrorEvent', 'PopStateEvent', 'HashChangeEvent', 'PageTransitionEvent',
               'PromiseRejectionEvent', 'CloseEvent', 'ProgressEvent', 'StorageEvent', 'CustomEvent', 'SubmitEvent', 'ToggleEvent',
               'FormDataEvent', 'BeforeUnloadEvent'];
  names.forEach(function(n) {
    assert_equals(typeof self[n], 'function', n + ' exists');
    assert_throws_js(TypeError, function() { self[n]('x'); }, n + ' needs new');
    if (n !== 'BeforeUnloadEvent') assert_equals(self[n].length >= 1 || n === 'Event', true, n + '.length');
    var proto = self[n].prototype;
    assert_true(Event.prototype.isPrototypeOf(proto) || proto === Event.prototype, n + ' inherits Event');
  });
}, 'Event interfaces are constructible and inherit Event');
