// Window members (docs/design/browser.md §3): the [Global] shape, the viewport metrics, BarProp, Screen, VisualViewport,
// base64, event handler attributes. Values are those of tests/probes/browser-core/window_values.chrome.json.
test(function() {
  assert_equals(window, self);
  assert_equals(window, globalThis);
  assert_equals(window.window, window);
  assert_equals(frames, window);
  assert_equals(top, window);
  assert_equals(parent, window);
  assert_equals(window.document.defaultView, window);
  assert_true(window instanceof EventTarget);
  assert_true(window instanceof Window);
  assert_equals(Object.prototype.toString.call(window), '[object Window]');
}, 'the global is its own WindowProxy');

test(function() {
  for (const name of ['window', 'document', 'top']) {
    const d = Object.getOwnPropertyDescriptor(window, name);
    assert_true(!!d.get, name + ' is an accessor');
    assert_false(d.configurable, name + ' is [LegacyUnforgeable]');
    assert_true(d.enumerable, name);
  }
  for (const name of ['self', 'frames', 'name', 'innerWidth', 'onload', 'event', 'origin', 'navigator']) {
    const d = Object.getOwnPropertyDescriptor(window, name);
    assert_true(!!d && !!d.get, name + ' is an own accessor');
    assert_true(d.configurable, name);
  }
  const d = Object.getOwnPropertyDescriptor(window, 'setTimeout');
  assert_equals(typeof d.value, 'function');
  assert_true(d.writable && d.enumerable && d.configurable);
}, 'property descriptors follow WebIDL [Global]');

test(function() {
  assert_equals(innerWidth, 1280);
  assert_equals(innerHeight, 720);
  assert_equals(outerWidth, 1280);
  assert_equals(outerHeight, 720);
  assert_equals(devicePixelRatio, 1);
  assert_equals(scrollX, 0);
  assert_equals(pageYOffset, 0);
  assert_equals(screenX, 22);
  assert_equals(screenLeft, 22);
  assert_equals(length, 0);
  assert_equals(frameElement, null);
  assert_equals(opener, null);
  assert_equals(closed, false);
  assert_equals(status, '');
  assert_equals(name, '');
  assert_equals(originAgentCluster, true);
  assert_equals(crossOriginIsolated, false);
}, 'metrics and simple attributes');

test(function() {
  name = 'one';
  assert_equals(window.name, 'one');
  name = '';
  status = 'busy';
  assert_equals(window.status, 'busy');
  status = '';
  opener = 5;
  assert_equals(opener, 5);
  assert_true(Object.getOwnPropertyDescriptor(window, 'opener').writable, 'opener became a data property');
  delete window.opener;
}, 'name, status and opener are writable');

test(function() {
  const saved = window.innerWidth;
  const own = Object.getOwnPropertyDescriptor(window, 'innerHeight');
  innerHeight = 7;
  assert_equals(window.innerHeight, 7);
  assert_true('value' in Object.getOwnPropertyDescriptor(window, 'innerHeight'), '[Replaceable] became data');
  Object.defineProperty(window, 'innerHeight', own);
  assert_equals(window.innerHeight, 720);
  assert_equals(saved, 1280);
}, '[Replaceable] attributes');

test(function() {
  const before = scrollTo(0, 100);
  assert_true(before instanceof Promise);
  assert_equals(typeof scrollBy, 'function');
  scrollBy(1, 1);
  scroll({left: NaN, top: Infinity});
  scrollTo({behavior: 'instant', top: 0});
  assert_equals(moveTo(1, 2), undefined);
  assert_equals(resizeBy(1, 2), undefined);
  assert_equals(print(), undefined);
  assert_equals(alert(), undefined);
  assert_equals(alert('x'), undefined);
  assert_equals(confirm('x'), false);
  assert_equals(prompt('x', 'y'), null);
  assert_equals(captureEvents(), undefined);
  assert_equals(stop, window.stop);
  assert_equals(focus(), undefined);
  assert_equals(blur(), undefined);
}, 'scroll operations, dialogs and no-ops');

promise_test(async function(t) {
  assert_object_equals(await scrollTo(0, 0), {interrupted: false});
  await promise_rejects_js(t, TypeError, scrollTo({behavior: 'bogus'}));
}, 'scroll results');

test(function() {
  assert_equals(open(), null);
  assert_equals(open('about:blank'), null, '_blank creates no window');
  assert_equals(open('about:blank', 'nobody'), null, 'an unknown name creates no window');
  assert_equals(open('', '_self'), window, 'an empty URL navigates nothing');
  assert_equals(open('', '_top'), window);
  assert_equals(open('', '_self', 'noopener'), null);
  assert_throws_dom('SyntaxError', () => open('http://[bad', '_self'));
}, 'window.open: no new windows, existing targets are returned');

test(function() {
  for (const name of ['locationbar', 'menubar', 'personalbar', 'scrollbars', 'statusbar', 'toolbar']) {
    assert_true(window[name] instanceof BarProp, name);
    assert_equals(window[name].visible, true, name);
    assert_equals(window[name], window[name], name);
  }
  assert_equals(typeof external.AddSearchProvider, 'function');
  assert_equals(external.IsSearchProviderInstalled(), undefined);
}, 'BarProp and External');

test(function() {
  assert_equals(screen, window.screen);
  assert_true(screen instanceof Screen);
  assert_equals(screen.width, 1280);
  assert_equals(screen.height, 720);
  assert_equals(screen.availWidth, 1280);
  assert_equals(screen.availHeight, 720);
  assert_equals(screen.colorDepth, 24);
  assert_equals(screen.pixelDepth, 24);
}, 'Screen');

test(function() {
  assert_equals(visualViewport, window.visualViewport);
  assert_true(visualViewport instanceof VisualViewport);
  assert_equals(visualViewport.width, 1280);
  assert_equals(visualViewport.height, 720);
  assert_equals(visualViewport.scale, 1);
  assert_equals(visualViewport.offsetLeft, 0);
  assert_equals(visualViewport.offsetTop, 0);
  assert_equals(visualViewport.pageLeft, 0);
  assert_equals(visualViewport.pageTop, 0);
  assert_equals(visualViewport.onresize, null);
  const f = () => {};
  visualViewport.onscroll = f;
  assert_equals(visualViewport.onscroll, f);
  visualViewport.onscroll = null;
}, 'VisualViewport');

test(function() {
  assert_equals(btoa('hello'), 'aGVsbG8=');
  assert_equals(btoa(''), '');
  assert_equals(btoa('ÿ\u0000'), '/wA=');
  assert_equals(atob('aGVsbG8='), 'hello');
  assert_equals(atob(' aGVs bG8 '), 'hello');
  assert_equals(atob('aGVsbG8'), 'hello');
  assert_equals(atob(''), '');
  assert_equals(atob('/wA='), 'ÿ\u0000');
  assert_throws_dom('InvalidCharacterError', () => btoa('Ā'));
  assert_throws_dom('InvalidCharacterError', () => atob('a'));
  assert_throws_dom('InvalidCharacterError', () => atob('a$'));
  assert_throws_dom('InvalidCharacterError', () => atob('Āaaa'));
  assert_throws_js(TypeError, () => btoa());
  assert_equals(btoa(null), 'bnVsbA==');
}, 'atob and btoa (HTML §8.3)');

test(function() {
  const f = () => {};
  window.onload = f;
  assert_equals(window.onload, f);
  assert_equals(document.body ? document.body.onload : f, f, 'the body reflects the Window handler');
  window.onload = null;
  assert_equals(window.onload, null);
  window.onresize = 'text';
  assert_equals(window.onresize, null, 'a non-callable value is null');
  for (const name of ['onerror', 'onclick', 'onpointerdown', 'onanimationend', 'ontransitionend', 'onselectstart',
    'onselectionchange', 'onbeforeunload', 'onhashchange', 'onmessage', 'onpagereveal', 'onunhandledrejection', 'onwheel'])
    assert_equals(window[name], null, name);
  assert_false('ontouchstart' in window, 'desktop Chrome has no touch handlers');
  let calls = 0;
  window.onfocus = () => { calls++; };
  dispatchEvent(new Event('focus'));
  assert_equals(calls, 1);
  window.onfocus = null;
  dispatchEvent(new Event('focus'));
  assert_equals(calls, 1);
}, 'event handler attributes (HTML §8.1.8.2)');

test(function() {
  assert_equals(origin, 'null');
  assert_equals(isSecureContext, false);
  assert_equals(document.visibilityState, 'visible');
  assert_equals(document.hidden, false);
  assert_equals(document.hasFocus(), true);
}, 'origin, secure context and Page Visibility on about:blank');

test(function() {
  assert_equals(performance, window.performance);
  assert_true(performance instanceof Performance);
  assert_true(performance instanceof EventTarget);
  assert_equals(typeof performance.now(), 'number');
  assert_equals(typeof performance.timeOrigin, 'number');
  assert_equals(typeof performance.toJSON().timeOrigin, 'number');
  const m = performance.memory;
  assert_equals(Object.prototype.toString.call(m), '[object MemoryInfo]');
  assert_array_equals(Object.keys(Object.getPrototypeOf(m)), ['totalJSHeapSize', 'usedJSHeapSize', 'jsHeapSizeLimit']);
  assert_equals(m.jsHeapSizeLimit, 4294705152);
  assert_equals(m.usedJSHeapSize, 10000000);
  assert_equals(m.totalJSHeapSize, 10000000);
}, 'performance and performance.memory');

test(function() {
  assert_equals(crypto, window.crypto);
  assert_regexp_match(crypto.randomUUID(), /^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
  const array = new Uint32Array(4);
  assert_equals(crypto.getRandomValues(array), array);
  assert_true(array.some((v) => v !== 0));
  assert_throws_dom('TypeMismatchError', () => crypto.getRandomValues(new Float64Array(1)));
  assert_throws_dom('TypeMismatchError', () => crypto.getRandomValues(new DataView(new ArrayBuffer(1))));
  assert_throws_dom('QuotaExceededError', () => crypto.getRandomValues(new Uint8Array(65537)));
  assert_throws_js(TypeError, () => crypto.getRandomValues(1));
}, 'crypto');

test(function() {
  const s = getSelection();
  assert_equals(s, document.getSelection());
  assert_equals(s, window.getSelection());
  assert_equals(s.type, 'None');
}, 'getSelection is the document selection');

test(function() {
  assert_equals(event, undefined, 'no event outside a dispatch');
}, 'window.event');
test_skip_until('dom-event-current-event-hook', function() {
  let seen;
  addEventListener('x', function(e) { seen = window.event === e; }, {once: true});
  dispatchEvent(new Event('x'));
  assert_true(seen);
  assert_equals(event, undefined);
}, 'window.event during a dispatch (DOM §2.10 needs a hook in event_dispatch.cpp)');

test(function() {
  assert_equals(customElements, window.customElements);
  assert_true(customElements instanceof CustomElementRegistry);
  assert_equals(customElements.get('x-y'), undefined);
  class XY extends HTMLElement {}
  customElements.define('x-y', XY);
  assert_equals(customElements.get('x-y'), XY);
  const e = document.createElement('x-y');
  assert_true(e instanceof XY, 'createElement upgrades through the window registry');
  assert_true(new XY() instanceof XY);
}, 'customElements: a registry per Window');

test(function() {
  for (const pseudo of ['::-webkit-scrollbar', '::-webkit-scrollbar-thumb', '::-webkit-resizer', '::search-text'])
    assert_greater_than(getComputedStyle(document.documentElement, pseudo).length, 0, pseudo);
  assert_equals(getComputedStyle(document.documentElement, '::garbage').length, 0);
}, 'getComputedStyle accepts Chrome-only pseudo-elements');
