// webapi-storage-idb: Web Storage behaviour in Chrome: key order, coercions, quota, named properties, events shape.
const out = {};
const t = (name, f) => { try { out[name] = f(); } catch (e) { out[name] = 'throws ' + e.name + ': ' + e.message; } };
localStorage.clear(); sessionStorage.clear();
t('order', () => { for (const k of ['b', 'a', 'c', 'B', '10', '9', 'é', 'Z']) localStorage.setItem(k, 'v'); return Object.keys(localStorage).join(','); });
t('keyFn', () => [0, 1, 2, 7, 8, 99].map(i => localStorage.key(i)));
t('length', () => localStorage.length);
t('coerce', () => { localStorage.clear(); localStorage.setItem(1, {a: 1}); localStorage.setItem(null, undefined); return [localStorage.getItem('1'), localStorage.getItem('null'), localStorage['1'], localStorage.getItem('zz')]; });
t('named', () => { localStorage.clear(); localStorage.foo = 5; localStorage['bar baz'] = 'x'; return [localStorage.getItem('foo'), localStorage.foo, 'foo' in localStorage, Object.keys(localStorage), delete localStorage.foo, localStorage.length]; });
t('shadow', () => { localStorage.clear(); localStorage.setItem('length', 'L'); localStorage.setItem('getItem', 'G'); return [typeof localStorage.length, typeof localStorage.getItem, localStorage.getItem('length')]; });
t('index', () => { localStorage.clear(); localStorage.setItem('0', 'zero'); return [localStorage[0], localStorage['0'], localStorage.getItem('0')]; });
t('proto', () => [Object.prototype.toString.call(localStorage), Object.getPrototypeOf(localStorage) === Storage.prototype, localStorage === window.localStorage, localStorage !== sessionStorage]);
t('descriptor', () => { localStorage.clear(); localStorage.a = 1; const d = Object.getOwnPropertyDescriptor(localStorage, 'a'); return [d.value, d.writable, d.enumerable, d.configurable]; });
t('define', () => { Object.defineProperty(localStorage, 'dd', {value: 7, configurable: true}); return localStorage.getItem('dd'); });
t('quota', () => { localStorage.clear(); const big = 'x'.repeat(5 * 1024 * 1024 / 2 - 10); localStorage.setItem('k', big); try { localStorage.setItem('k2', 'yyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy'); } catch (e) { return [e.name, e.message, e.code, e instanceof DOMException, localStorage.length]; } return 'no throw'; });
t('quotaBoundary', () => { localStorage.clear(); const half = 5 * 1024 * 1024 / 2; let ok = null; try { localStorage.setItem('', 'x'.repeat(half)); ok = 'ok-full'; } catch (e) { ok = 'fail-full ' + e.name; } localStorage.clear(); try { localStorage.setItem('k', 'x'.repeat(half - 1)); ok += ' ok-keyplus'; } catch (e) { ok += ' fail-keyplus'; } return ok; });
localStorage.clear();
t('clear', () => { localStorage.setItem('a', 1); localStorage.clear(); return localStorage.length; });
t('sessionSep', () => { sessionStorage.setItem('s', '1'); return [localStorage.getItem('s'), sessionStorage.getItem('s')]; });
t('storageEvent', () => { const e = new StorageEvent('storage', {key: 'k', oldValue: 'o', newValue: 'n', url: 'u', storageArea: localStorage}); return [e.key, e.oldValue, e.newValue, e.url, e.storageArea === localStorage, e.bubbles, e.cancelable]; });
t('storageEventDefaults', () => { const e = new StorageEvent('storage'); return [e.key, e.oldValue, e.newValue, e.url, e.storageArea]; });
t('storageManager', () => [Object.prototype.toString.call(navigator.storage), typeof navigator.storage.estimate, navigator.storage === navigator.storage]);
await Promise.all([navigator.storage.persisted().then(v => out.persisted = v), navigator.storage.persist().then(v => out.persist = v), navigator.storage.estimate().then(v => out.estimateKeys = Object.keys(v).sort().join(',') + ' ' + (typeof v.usage) + (typeof v.quota))]);
t('ctorStorage', () => { new Storage(); });
t('proto2', () => Object.getOwnPropertyNames(Storage.prototype).sort().join(','));
t('storeNames', () => Object.getOwnPropertyNames(StorageManager.prototype).sort().join(','));
try {
// Storage events across windows. The srcdoc frame inherits the file: origin in Chrome, so its window is scriptable here.
const f = document.createElement('iframe'); f.srcdoc = ''; document.body.append(f);
await new Promise(r => f.onload = r);
const events = [];
f.contentWindow.addEventListener('storage', e => events.push([e.key, e.oldValue, e.newValue, e.url === location.href, e.storageArea === f.contentWindow.localStorage, e.storageArea === f.contentWindow.sessionStorage]));
f.contentWindow.localStorage.length;
localStorage.setItem('ev', '1'); localStorage.setItem('ev', '1'); localStorage.setItem('ev', '2'); localStorage.removeItem('ev'); localStorage.removeItem('ev'); localStorage.clear(); localStorage.clear();
sessionStorage.setItem('sess', '1');
await new Promise(r => setTimeout(r, 50));
out.events = events;
out.selfEvents = await new Promise(r => { let n = 0; addEventListener('storage', () => n++); f.contentWindow.localStorage.setItem('x', 'y'); setTimeout(() => r(n), 50); });
} catch (e) { out.events = 'throws ' + e.name; }
return out;
