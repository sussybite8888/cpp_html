// webapi-device-stubs: the members a page reaches after the first call (event handler attributes, Notification
// attributes and options, device event init dictionaries, clearWatch, brand checks). Captured with Chrome 159.
const out = [];
const show = (v) => v === undefined ? 'undefined' : typeof v === 'function' ? 'function' : typeof v === 'number' && !Number.isFinite(v) ? String(v) : JSON.stringify(v);
const sync = (label, fn) => {
  try { out.push(label + '\t' + show(fn())); } catch (e) { out.push(label + '\tthrew\t' + e.name + '\t' + e.message); }
};
const settle = async (label, fn) => {
  try { out.push(label + '\tresolved\t' + show(await fn())); } catch (e) { out.push(label + '\trejected\t' + e.name + '\t' + e.message); }
};
const wait = (ms) => new Promise((r) => setTimeout(r, ms));
const own = (proto, name) => Object.getOwnPropertyDescriptor(proto, name);

// --- event handler attributes ---
const status = await navigator.permissions.query({ name: 'geolocation' });
for (const [label, target] of [['status', status], ['orientation', screen.orientation], ['clipboard-n', new Notification('n')]]) {
  const names = label === 'clipboard-n' ? ['onclick', 'onshow', 'onerror', 'onclose'] : ['onchange'];
  for (const name of names) {
    const l = label === 'clipboard-n' ? 'notification' : label;
    sync(l + ' ' + name + ' default', () => target[name]);
    const fn = () => {};
    sync(l + ' ' + name + ' set', () => { target[name] = fn; return target[name] === fn; });
    sync(l + ' ' + name + ' set 5', () => { target[name] = 5; return target[name]; });
    sync(l + ' ' + name + ' set object', () => { const o = {}; target[name] = o; return target[name] === o; });
    sync(l + ' ' + name + ' set null', () => { target[name] = null; return target[name]; });
  }
}
sync('onchange fires for a dispatched event', () => {
  let seen = '';
  status.onchange = function (e) { seen = e.type + ' ' + (this === status); };
  status.dispatchEvent(new Event('change'));
  status.onchange = null;
  return seen;
});

// --- Notification ---
const props = ['title', 'body', 'dir', 'lang', 'tag', 'icon'];
const dump = (n) => props.map((p) => p + '=' + show(n[p])).join(' ');
sync('notification defaults', () => dump(new Notification('t')));
sync('notification options', () => dump(new Notification('t', { body: 'b', dir: 'rtl', lang: 'en', tag: 'g', icon: 'https://example.com/i.png' })));
sync('notification converted options', () => dump(new Notification(5, { body: 7, tag: null })));
sync('notification null options', () => new Notification('t', null).body);
sync('notification undefined options', () => new Notification('t', undefined).body);
sync('notification number options', () => new Notification('t', 5).body);
sync('notification bad dir', () => new Notification('t', { dir: 'up' }).dir);
sync('notification throwing body', () => new Notification('t', { get body() { throw new RangeError('boom'); } }).body);
sync('notification no title', () => new Notification().title);
sync('notification close', () => new Notification('x').close());
sync('notification close twice', () => { const n = new Notification('x'); n.close(); return n.close(); });
sync('notification class', () => Object.prototype.toString.call(new Notification('x')));

// --- device events ---
const evDump = (e) => [e.type, e.bubbles, e.cancelable, e.composed, e.isTrusted].join(',');
sync('orientation defaults', () => { const e = new DeviceOrientationEvent('o'); return evDump(e) + ' ' + [e.alpha, e.beta, e.gamma, e.absolute].map(show).join(','); });
sync('orientation init', () => { const e = new DeviceOrientationEvent('o', { bubbles: true, cancelable: true, composed: true, alpha: 5, beta: null, gamma: '2', absolute: 1 }); return evDump(e) + ' ' + [e.alpha, e.beta, e.gamma, e.absolute].map(show).join(','); });
sync('orientation alpha NaN', () => new DeviceOrientationEvent('o', { alpha: 'abc' }).alpha);
sync('orientation gamma Infinity', () => new DeviceOrientationEvent('o', { gamma: Infinity }).gamma);
sync('orientation init number', () => new DeviceOrientationEvent('o', 5).alpha);
sync('orientation init null', () => new DeviceOrientationEvent('o', null).alpha);
sync('orientation throwing alpha', () => new DeviceOrientationEvent('o', { get alpha() { throw new RangeError('boom'); } }).alpha);
sync('orientation getter order', () => {
  const read = [];
  const init = new Proxy({}, { get(_, k) { read.push(String(k)); return undefined; } });
  new DeviceOrientationEvent('o', init);
  return read.join(',');
});
sync('orientation bubbles from a child', () => {
  let seen = false;
  const outer = document.getElementById('outer');
  outer.addEventListener('deviceorientation', () => { seen = true; });
  document.getElementById('inner').dispatchEvent(new DeviceOrientationEvent('deviceorientation', { bubbles: true }));
  return seen;
});
const motionDump = (e) => evDump(e) + ' interval=' + show(e.interval) + ' a=' + acc(e.acceleration) + ' g=' + acc(e.accelerationIncludingGravity) + ' r=' + rate(e.rotationRate);
const acc = (a) => a === null ? 'null' : [a.x, a.y, a.z].map(show).join('/');
const rate = (a) => a === null ? 'null' : [a.alpha, a.beta, a.gamma].map(show).join('/');
sync('motion defaults', () => motionDump(new DeviceMotionEvent('m')));
sync('motion init', () => motionDump(new DeviceMotionEvent('m', { bubbles: true, acceleration: { x: 1, z: '3' }, accelerationIncludingGravity: {}, rotationRate: { beta: 2 }, interval: 16 })));
sync('motion null members', () => motionDump(new DeviceMotionEvent('m', { acceleration: null, rotationRate: undefined })));
sync('motion acceleration number', () => new DeviceMotionEvent('m', { acceleration: 5 }).acceleration);
sync('motion interval NaN', () => new DeviceMotionEvent('m', { interval: 'x' }).interval);
sync('motion same object', () => { const e = new DeviceMotionEvent('m', { acceleration: { x: 1 } }); return e.acceleration === e.acceleration; });
sync('motion acceleration class', () => Object.prototype.toString.call(new DeviceMotionEvent('m', { acceleration: {} }).acceleration));
sync('motion getter order', () => {
  const read = [];
  const init = new Proxy({}, { get(_, k) { read.push(String(k)); return undefined; } });
  new DeviceMotionEvent('m', init);
  return read.join(',');
});
sync('createEvent orientation', () => { const e = document.createEvent('DeviceOrientationEvent'); return evDump(e) + ' ' + show(e.alpha); });
sync('createEvent motion', () => { const e = document.createEvent('DeviceMotionEvent'); return evDump(e) + ' ' + show(e.acceleration) + ' ' + show(e.interval); });
sync('createEvent uninitialised dispatch', () => document.body.dispatchEvent(document.createEvent('DeviceMotionEvent')));

// --- geolocation ---
const calls = [];
sync('watch ids', () => {
  const a = navigator.geolocation.watchPosition(() => {}, () => calls.push('a'));
  const b = navigator.geolocation.watchPosition(() => {}, () => calls.push('b'));
  navigator.geolocation.clearWatch(a);
  return b - a;
});
sync('clearWatch unknown', () => navigator.geolocation.clearWatch(12345));
sync('clearWatch no argument', () => navigator.geolocation.clearWatch());
sync('getCurrentPosition bad error callback', () => navigator.geolocation.getCurrentPosition(() => {}, 5));
sync('getCurrentPosition no argument', () => navigator.geolocation.getCurrentPosition());
sync('getCurrentPosition null error callback', () => navigator.geolocation.getCurrentPosition(() => {}, null));
await wait(200);
out.push('cleared watch callbacks\t' + calls.join(','));
let reported = '';
window.onerror = (message) => { reported = message; return true; };
navigator.geolocation.getCurrentPosition(() => {}, () => { throw new Error('from the error callback'); });
await wait(200);
out.push('throwing error callback\t' + reported);
window.onerror = null;

// --- identity and brand checks ---
sync('same objects', () => [navigator.permissions === navigator.permissions, navigator.geolocation === navigator.geolocation, navigator.clipboard === navigator.clipboard, screen.orientation === screen.orientation].join(','));
sync('expando', () => { navigator.geolocation.mark = 1; screen.orientation.mark = 2; return navigator.geolocation.mark + screen.orientation.mark; });
await settle('query on {}', () => Permissions.prototype.query.call({}, { name: 'geolocation' }));
await settle('requestFullscreen on {}', () => Element.prototype.requestFullscreen.call({}));
await settle('requestPointerLock on document', () => Element.prototype.requestPointerLock.call(document));
await settle('exitFullscreen on {}', () => Document.prototype.exitFullscreen.call({}));
await settle('clipboard.read on {}', () => Clipboard.prototype.read.call({}));
await settle('clipboard.write on {}', () => Clipboard.prototype.write.call({}, []));
await settle('orientation.lock on {}', () => ScreenOrientation.prototype.lock.call({}, 'any'));
sync('vibrate on {}', () => Navigator.prototype.vibrate.call({}, 1));
sync('permissions getter on {}', () => own(Navigator.prototype, 'permissions').get.call({}));
sync('geolocation getter on {}', () => own(Navigator.prototype, 'geolocation').get.call({}));
sync('clipboard getter on {}', () => own(Navigator.prototype, 'clipboard').get.call({}));
sync('orientation getter on {}', () => own(Screen.prototype, 'orientation').get.call({}));
await settle('clipboard.write not a sequence', () => navigator.clipboard.write(5));
await settle('clipboard.write string', () => navigator.clipboard.write('ab'));
await settle('clipboard.write empty set', () => navigator.clipboard.write(new Set()));
sync('fullscreenEnabled', () => document.fullscreenEnabled);
sync('fullscreen', () => document.fullscreen);
sync('fullscreen set', () => { document.fullscreen = true; return document.fullscreen; });
sync('fullscreenEnabled set', () => { document.fullscreenEnabled = false; return document.fullscreenEnabled; });
sync('exitPointerLock', () => document.exitPointerLock());
sync('inert fullscreenEnabled', () => document.implementation.createHTMLDocument('').fullscreenEnabled);
sync('inert exitPointerLock', () => document.implementation.createHTMLDocument('').exitPointerLock());
return out.join('\n');
