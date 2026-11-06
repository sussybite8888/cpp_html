// Chrome's values for the Window, Navigator, Screen, VisualViewport, BarProp and MediaQueryList members browser-core
// binds (html_render --probe gives the same object, src/browser/test/browser_core_test.cpp compares them).
const read = (o, names) => Object.fromEntries(names.map((n) => {
  try { const v = o[n]; return [n, typeof v === 'function' ? 'function' : v === undefined ? 'undefined' : v]; }
  catch (e) { return [n, 'THROW ' + e.name]; }
}));
const types = (o, names) => Object.fromEntries(names.map((n) => {
  try { return [n, typeof o[n]]; } catch (e) { return [n, 'THROW ' + e.name]; }
}));
const mql = matchMedia('(min-width: 100px)');
const invalid = matchMedia('not a query (');
const desc = (o, n) => {
  const d = Object.getOwnPropertyDescriptor(o, n);
  if (!d) return null;
  return {own: true, enumerable: d.enumerable, configurable: d.configurable, kind: 'value' in d ? 'data' : 'accessor',
          writable: d.writable === undefined ? null : d.writable};
};
const out = {};
out.window = read(window, ['innerWidth', 'innerHeight', 'outerWidth', 'outerHeight', 'scrollX', 'scrollY', 'pageXOffset',
  'pageYOffset', 'screenX', 'screenY', 'screenLeft', 'screenTop', 'devicePixelRatio', 'name', 'status', 'closed', 'length',
  'opener', 'frameElement', 'origin', 'isSecureContext', 'crossOriginIsolated', 'originAgentCluster', 'event']);
out.windowTypes = types(window, ['atob', 'btoa', 'alert', 'confirm', 'prompt', 'print', 'open', 'close', 'stop', 'focus', 'blur',
  'postMessage', 'captureEvents', 'releaseEvents', 'moveTo', 'moveBy', 'resizeTo', 'resizeBy', 'scroll', 'scrollTo', 'scrollBy',
  'getSelection', 'matchMedia', 'requestIdleCallback', 'cancelIdleCallback', 'requestAnimationFrame', 'cancelAnimationFrame',
  'setTimeout', 'setInterval', 'clearTimeout', 'clearInterval', 'queueMicrotask', 'structuredClone', 'reportError',
  'scheduler', 'performance', 'crypto', 'customElements', 'visualViewport', 'screen', 'navigator', 'clientInformation', 'history',
  'location', 'external', 'locationbar', 'menubar', 'personalbar', 'scrollbars', 'statusbar', 'toolbar', 'ontouchstart',
  'onload', 'onerror', 'onclick', 'onpointerdown', 'onanimationend', 'ontransitionend', 'onselectstart', 'onselectionchange',
  'onbeforeunload', 'onpagereveal', 'onpageswap', 'onsnapchanged', 'onsnapchanging', 'navigation', 'TaskController', 'TaskSignal',
  'Scheduler', 'TaskPriorityChangeEvent', 'IdleDeadline', 'MediaQueryList', 'MediaQueryListEvent', 'Screen', 'VisualViewport',
  'BarProp', 'Navigator', 'NavigatorUAData', 'UserActivation', 'PluginArray', 'Plugin', 'MimeTypeArray', 'MimeType', 'External',
  'Crypto', 'Performance']);
out.descriptors = {};
for (const n of ['window', 'self', 'document', 'location', 'top', 'frames', 'parent', 'name', 'innerWidth', 'setTimeout',
  'requestAnimationFrame', 'onload', 'navigator', 'event', 'origin', 'performance', 'scheduler'])
  out.descriptors[n] = desc(window, n);
out.scrollReturn = String(window.scrollTo(0, 0));
out.navigator = read(navigator, ['appCodeName', 'appName', 'platform', 'product', 'productSub', 'vendor', 'vendorSub',
  'language', 'onLine', 'cookieEnabled', 'pdfViewerEnabled', 'hardwareConcurrency', 'webdriver', 'maxTouchPoints', 'oscpu', 'taintEnabled',
  'registerProtocolHandler', 'unregisterProtocolHandler', 'javaEnabled', 'sendBeacon', 'userActivation']);
out.languages = navigator.languages.slice();
out.languagesFrozen = Object.isFrozen(navigator.languages);
out.languagesSame = navigator.languages === navigator.languages;
out.javaEnabled = navigator.javaEnabled();
out.userActivation = {hasBeenActive: navigator.userActivation.hasBeenActive, isActive: navigator.userActivation.isActive};
out.plugins = {length: navigator.plugins.length, names: Array.from(navigator.plugins).map((p) => [p.name, p.description, p.filename, p.length]),
  str: String(navigator.plugins), namedPdf: navigator.plugins['PDF Viewer'] ? navigator.plugins['PDF Viewer'].name : null, ownKeys: Object.getOwnPropertyNames(navigator.plugins).slice(0, 12)};
out.mimeTypes = {length: navigator.mimeTypes.length, list: Array.from(navigator.mimeTypes).map((m) => [m.type, m.description, m.suffixes, m.enabledPlugin.name])};
out.uaData = navigator.userAgentData ? {brands: navigator.userAgentData.brands, mobile: navigator.userAgentData.mobile,
  platform: navigator.userAgentData.platform, json: navigator.userAgentData.toJSON(),
  frozen: Object.isFrozen(navigator.userAgentData.brands),
  high: await navigator.userAgentData.getHighEntropyValues(['architecture', 'bitness', 'brands', 'formFactors', 'fullVersionList', 'mobile', 'model', 'platform', 'platformVersion', 'uaFullVersion', 'wow64', 'bogus']),
  highEmpty: await navigator.userAgentData.getHighEntropyValues([])} : null;
out.screen = read(screen, ['width', 'height', 'availWidth', 'availHeight', 'availLeft', 'availTop', 'colorDepth', 'pixelDepth', 'isExtended', 'onchange']);
out.screenEventTarget = screen instanceof EventTarget;
out.visualViewport = read(visualViewport, ['offsetLeft', 'offsetTop', 'pageLeft', 'pageTop', 'width', 'height', 'scale', 'onresize', 'onscroll', 'onscrollend']);
out.bars = Object.fromEntries(['locationbar', 'menubar', 'personalbar', 'scrollbars', 'statusbar', 'toolbar'].map((n) => [n, window[n].visible]));
out.mql = {media: mql.media, matches: mql.matches, invalidMedia: invalid.media, invalidMatches: invalid.matches, onchange: mql.onchange,
  str: Object.prototype.toString.call(mql), emptyMedia: matchMedia('').media, emptyMatches: matchMedia('').matches,
  normalized: matchMedia('(MIN-WIDTH:100px) , print').media};
{ const e = new MediaQueryListEvent('change', {media: 'x', matches: true, bubbles: true}); out.mqlEvent = [e.media, e.matches, e.bubbles, e.type]; }
out.base64 = {btoa: btoa('hello'), atob: atob('aGVsbG8='), atobSpace: atob(' aGVs bG8 '), atobNoPad: atob('aGVsbG8')};
for (const [k, f] of Object.entries({btoaBad: () => btoa('Ā'), atobBad: () => atob('a'), atobBad2: () => atob('a$')}))
  try { out.base64[k] = f(); } catch (e) { out.base64[k] = e.name + ': ' + e.message; }
out.memory = performance.memory ? {str: Object.prototype.toString.call(performance.memory),
  keys: Object.keys(Object.getPrototypeOf(performance.memory)), limitType: typeof performance.memory.jsHeapSizeLimit} : null;
out.visibility = {state: document.visibilityState, hidden: document.hidden, hasFocus: document.hasFocus()};
out.idle = await new Promise((r) => requestIdleCallback((d) => r({didTimeout: d.didTimeout, positive: d.timeRemaining() > 0, atMost50: d.timeRemaining() <= 50, str: Object.prototype.toString.call(d)})));
out.order = await new Promise((resolve) => {
  const log = [];
  setTimeout(() => log.push('timeout0'), 0);
  requestAnimationFrame(() => log.push('raf'));
  scheduler.postTask(() => log.push('bg'), {priority: 'background'});
  scheduler.postTask(() => log.push('vis'), {priority: 'user-visible'});
  scheduler.postTask(() => log.push('blk'), {priority: 'user-blocking'});
  Promise.resolve().then(() => log.push('micro'));
  queueMicrotask(() => log.push('micro2'));
  setTimeout(() => resolve(log), 200);
});
out.postTask = {result: await scheduler.postTask(() => 42), thenable: await scheduler.postTask(() => Promise.resolve(7)),
  thrown: await scheduler.postTask(() => { throw new RangeError('r'); }).catch((e) => e.name + ':' + e.message),
  delay: await scheduler.postTask(() => 'd', {delay: 5}),
  yieldResult: String(await scheduler.yield()),
  badPriority: await scheduler.postTask(() => 1, {priority: 'nope'}).then(() => 'resolved', (e) => e.name),
  aborted: await (() => { const c = new AbortController(); c.abort(); return scheduler.postTask(() => 1, {signal: c.signal}).catch((e) => e.name); })(),
  abortLater: await (() => { const c = new AbortController(); const p = scheduler.postTask(() => 1, {signal: c.signal, delay: 100}); c.abort(new Error('why')); return p.catch((e) => e.message); })()};
out.postMessage = await new Promise((resolve) => {
  addEventListener('message', function m(e) {
    removeEventListener('message', m);
    resolve({data: e.data, origin: e.origin, sourceIsWindow: e.source === window, lastEventId: e.lastEventId, isTrusted: e.isTrusted, bubbles: e.bubbles, cancelable: e.cancelable});
  });
  postMessage({a: [1, 2], s: 'x'}, '*');
});
try { postMessage(() => 1, '*'); out.postMessageClone = 'no throw'; } catch (e) { out.postMessageClone = e.name; }
try { postMessage(1, 'not a url'); out.postMessageOrigin = 'no throw'; } catch (e) { out.postMessageOrigin = e.name + ': ' + e.message; }
out.timers = {ids: typeof setTimeout(() => {}, 0), clearUnknown: String(clearTimeout(123456)), strHandler: await new Promise((r) => { window.__strRes = r; setTimeout('__strRes(typeof this === "object" && this === window)', 0); }),
  args: await new Promise((r) => setTimeout((a, b) => r([a, b]), 0, 1, 'two')), lenST: setTimeout.length, lenSI: setInterval.length,
  nameST: setTimeout.name};
out.handlers = (() => { const f = () => {}; window.onload = f; const same = window.onload === f; window.onload = null;
  window.onresize = 'text'; const str = window.onresize; document.body && (document.body.onblur = f); const refl = window.onblur === f; window.onblur = null; return {same, str, refl}; })();
out.selection = {type: typeof getSelection(), same: getSelection() === document.getSelection()};
out.customElements = {same: customElements === window.customElements, get: String(customElements.get('x-y'))};
out.pseudo = {scrollbar: getComputedStyle(document.documentElement, '::-webkit-scrollbar').length > 0, search: getComputedStyle(document.documentElement, '::search-text').length > 0, garbage: getComputedStyle(document.documentElement, '::garbage').length};
return out;
