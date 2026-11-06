// HTML §7.2.3: Chrome's allow/deny list for every WindowProxy and Location property, seen from a file: page through a
// data: iframe (an opaque origin). Each property: what get, set, `in`, delete and defineProperty do, and the
// shape of the own property descriptor. The names are fixed so that both engines report the same list.
const windowNames = ['window', 'self', 'document', 'name', 'location', 'history', 'customElements', 'locationbar', 'menubar',
  'personalbar', 'scrollbars', 'statusbar', 'toolbar', 'status', 'close', 'closed', 'stop', 'focus', 'blur', 'frames', 'length',
  'top', 'opener', 'parent', 'frameElement', 'open', 'navigator', 'clientInformation', 'originAgentCluster', 'alert', 'confirm',
  'prompt', 'print', 'postMessage', 'captureEvents', 'releaseEvents', 'external', 'event', 'matchMedia', 'screen', 'visualViewport',
  'moveTo', 'moveBy', 'resizeTo', 'resizeBy', 'innerWidth', 'innerHeight', 'scrollX', 'pageXOffset', 'scrollY', 'pageYOffset',
  'scroll', 'scrollTo', 'scrollBy', 'screenX', 'screenLeft', 'screenY', 'screenTop', 'outerWidth', 'outerHeight', 'devicePixelRatio',
  'getComputedStyle', 'getSelection', 'requestAnimationFrame', 'cancelAnimationFrame', 'requestIdleCallback', 'cancelIdleCallback',
  'setTimeout', 'clearTimeout', 'setInterval', 'clearInterval', 'queueMicrotask', 'structuredClone', 'atob', 'btoa', 'fetch',
  'origin', 'isSecureContext', 'crossOriginIsolated', 'performance', 'crypto', 'onload', 'onerror', 'onmessage', 'onhashchange',
  'onpopstate', 'addEventListener', 'removeEventListener', 'dispatchEvent', 'toString', 'valueOf', 'hasOwnProperty', 'constructor',
  '__proto__', 'Window', 'Object', 'Array', 'childVar', 'grandchild', 'kid', 'notThere', 'then', '0', '1', '2'];
const locationNames = ['href', 'origin', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'assign', 'replace',
  'reload', 'ancestorOrigins', 'toString', 'valueOf', 'constructor', '__proto__', 'notThere', 'then'];
function outcome(fn) {
  try {
    const v = fn();
    if (v === null) return 'null';
    if (typeof v === 'function' || typeof v === 'object') return typeof v;
    return typeof v;
  } catch (e) {
    return e.name;
  }
}
function descriptor(o, k) {
  try {
    const d = Object.getOwnPropertyDescriptor(o, k);
    if (!d) return 'none';
    const parts = [];
    if ('value' in d) parts.push('value:' + (d.value === null ? 'null' : typeof d.value), d.writable ? 'w' : 'nw');
    if ('get' in d) parts.push('get:' + typeof d.get, 'set:' + typeof d.set);
    parts.push(d.enumerable ? 'e' : 'ne', d.configurable ? 'c' : 'nc');
    return parts.join(' ');
  } catch (e) {
    return e.name;
  }
}
function report(o, names, sets) {
  const out = {};
  for (const k of names) {
    out[k] = {
      get: outcome(() => o[k]),
      has: (() => { try { return k in o ? 'yes' : 'no'; } catch (e) { return e.name; } })(),
      own: descriptor(o, k),
    };
  }
  return out;
}
// Mutations go last, on a frame nothing else reads: writes that succeed must not disturb the read list.
function mutate(o, names, sets) {
  const out = {};
  for (const k of names) {
    out[k] = {
      define: outcome(() => Object.defineProperty(o, k, {value: 1, configurable: true})),
      del: outcome(() => delete o[k]),
    };
    if (sets.includes(k)) out[k].set = outcome(() => { o[k] = 'set-value'; return 1; });
  }
  return out;
}
function named(fn) {
  try {
    const v = fn();
    return typeof v === 'function' ? `${v.name}/${v.length}` : typeof v;
  } catch (e) {
    return e.name;
  }
}
const f = document.getElementById('f');
const w = f.contentWindow;
const out = {};
out.topSameAsSelf = window.top === window;
out.contentDocument = f.contentDocument === null ? 'null' : typeof f.contentDocument;
out.getSVGDocument = outcome(() => f.getSVGDocument());
out.window = report(w, windowNames);
const l = w.location;
out.location = report(l, locationNames);
out.windowKeys = outcome(() => Object.keys(w).length);
out.windowOwnNames = (() => { try { return Object.getOwnPropertyNames(w); } catch (e) { return e.name; } })();
out.windowSymbols = (() => { try { return Object.getOwnPropertySymbols(w).map(String); } catch (e) { return e.name; } })();
out.locationOwnNames = (() => { try { return Object.getOwnPropertyNames(l); } catch (e) { return e.name; } })();
out.locationSymbols = (() => { try { return Object.getOwnPropertySymbols(l).map(String); } catch (e) { return e.name; } })();
out.windowProto = outcome(() => Object.getPrototypeOf(w));
out.locationProto = outcome(() => Object.getPrototypeOf(l));
out.windowToStringTag = outcome(() => w[Symbol.toStringTag]);
out.windowHasInstance = outcome(() => w[Symbol.hasInstance]);
out.windowConcat = outcome(() => w[Symbol.isConcatSpreadable]);
out.windowIterator = outcome(() => w[Symbol.iterator]);
out.windowToStringCall = outcome(() => String(w));
out.objectToString = outcome(() => Object.prototype.toString.call(w));
out.locationToStringCall = outcome(() => String(l));
out.objectLocationToString = outcome(() => Object.prototype.toString.call(l));
out.identity = {
  windowSelf: outcome(() => w.window) === 'object' && w.window === w,
  selfSelf: w.self === w,
  framesSelf: w.frames === w,
  parent: w.parent === window,
  top: w.top === window,
  postMessage: w.postMessage === w.postMessage,
  close: w.close === w.close,
  location: w.location === w.location,
  replace: l.replace === l.replace,
  length: w.length,
  closed: w.closed,
  opener: w.opener,
  namedChild: typeof w.grandchild,
  indexedChild: typeof w[0],
  outOfRange: outcome(() => w[1]),
  closeName: named(() => w.close),
  postMessageName: named(() => w.postMessage),
  focusName: named(() => w.focus),
  replaceName: named(() => l.replace),
  locationGetName: named(() => Object.getOwnPropertyDescriptor(w, 'location').get),
  locationSetName: named(() => Object.getOwnPropertyDescriptor(w, 'location').set),
  hrefSetName: named(() => Object.getOwnPropertyDescriptor(l, 'href').set),
  hrefGet: named(() => Object.getOwnPropertyDescriptor(l, 'href').get),
};
out.callClose = outcome(() => w.close());
out.callFocus = outcome(() => w.focus());
out.callBlur = outcome(() => w.blur());
out.setLocationBad = outcome(() => { l.href = 'http://[bad'; return 1; });
out.replaceBad = outcome(() => l.replace('http://[bad'));
out.postMessage = await new Promise((resolve) => {
  window.addEventListener('message', (e) => resolve({data: e.data, origin: e.origin, sourceIsChild: e.source === w}), {once: true});
  w.postMessage('ping', '*');
});
const second = document.createElement('iframe');
second.src = f.src;
await new Promise((resolve) => { second.onload = resolve; document.body.append(second); });
const m = second.contentWindow;
const ml = m.location;
out.windowMutations = mutate(m, windowNames.filter((n) => n !== 'location' && n !== 'top'), ['name', 'status', 'opener', 'childVar', 'notThere', 'onload', 'document', '0']);
out.locationMutations = mutate(ml, locationNames, ['origin', 'protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'notThere']);
out.afterMutations = {postMessage: outcome(() => m.postMessage), close: outcome(() => m.close), replace: outcome(() => ml.replace), href: outcome(() => ml.href)};
out.setPrototypeOf = outcome(() => Object.setPrototypeOf(m, {}));
out.setPrototypeOfNull = outcome(() => Object.setPrototypeOf(m, null));
out.preventExtensions = outcome(() => Object.preventExtensions(m));
out.isExtensible = outcome(() => Object.isExtensible(m));
out.locationOwn = {
  ancestorOrigins: Array.from(location.ancestorOrigins),
  origin: location.origin,
  selfOrigin: self.origin,
};
const seen = await new Promise((resolve) => {
  const g = document.createElement('iframe');
  g.srcdoc = '<script>parent.fromSrcdoc = {origin: location.origin, selfOrigin: self.origin, href: location.href, ancestors: Array.from(location.ancestorOrigins), parentSame: (function(){try{return typeof parent.document}catch(e){return e.name}})()};<\/script>';
  g.onload = () => resolve(window.fromSrcdoc);
  document.body.append(g);
});
out.srcdoc = seen;
return out;
