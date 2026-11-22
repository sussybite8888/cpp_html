// Web Storage (HTML §12.2): localStorage and sessionStorage on a file: page (every file: document shares the storage key
// "file://"), the Storage interface, named properties, quota and the storage event. Chrome 157 reference values are in
// tests/probes/webapi-storage-idb/storage.js and storage_quota.js.
localStorage.clear();
sessionStorage.clear();

test(() => {
  assert_equals(Object.prototype.toString.call(localStorage), '[object Storage]');
  assert_equals(Object.getPrototypeOf(localStorage), Storage.prototype);
  assert_equals(window.localStorage, localStorage);
  assert_equals(window.sessionStorage, sessionStorage);
  assert_true(localStorage !== sessionStorage);
  assert_throws_js(TypeError, () => new Storage());
  assert_equals(Object.getOwnPropertyNames(Storage.prototype).sort().join(), 'clear,constructor,getItem,key,length,removeItem,setItem');
}, 'the objects and the interface');

test(() => {
  assert_equals(localStorage.length, 0);
  assert_equals(localStorage.setItem('a', 'b'), undefined);
  assert_equals(localStorage.getItem('a'), 'b');
  assert_equals(localStorage.getItem('missing'), null);
  assert_equals(localStorage.length, 1);
  assert_equals(localStorage.key(0), 'a');
  assert_equals(localStorage.key(1), null);
  assert_equals(localStorage.key(99), null);
  assert_equals(localStorage.removeItem('a'), undefined);
  assert_equals(localStorage.removeItem('a'), undefined);
  assert_equals(localStorage.length, 0);
  localStorage.setItem('x', '1');
  localStorage.setItem('y', '2');
  localStorage.clear();
  assert_equals(localStorage.length, 0);
}, 'getItem, setItem, key, removeItem, clear, length');

test(() => {
  localStorage.clear();
  localStorage.setItem(1, {a: 1});
  localStorage.setItem(null, undefined);
  assert_equals(localStorage.getItem('1'), '[object Object]');
  assert_equals(localStorage.getItem('null'), 'undefined');
  assert_equals(localStorage[1], '[object Object]');
  assert_throws_js(TypeError, () => localStorage.setItem('only-a-key'));
  assert_throws_js(TypeError, () => localStorage.getItem());
  const symbol = Symbol();
  assert_throws_js(TypeError, () => localStorage.setItem(symbol, 'x'));
  localStorage.clear();
}, 'arguments are converted to strings');

test(() => {
  localStorage.clear();
  localStorage.foo = 5;
  localStorage['bar baz'] = 'x';
  assert_equals(localStorage.getItem('foo'), '5');
  assert_equals(localStorage.foo, '5');
  assert_true('foo' in localStorage);
  assert_false('nope' in localStorage);
  assert_array_equals(Object.keys(localStorage).sort(), ['bar baz', 'foo']);
  assert_true(delete localStorage.foo);
  assert_equals(localStorage.getItem('foo'), null);
  assert_equals(localStorage.length, 1);
  const d = Object.getOwnPropertyDescriptor(localStorage, 'bar baz');
  assert_equals(d.value, 'x');
  assert_true(d.writable && d.enumerable && d.configurable);
  localStorage[0] = 'zero';
  assert_equals(localStorage.getItem('0'), 'zero');
  assert_equals(localStorage[0], 'zero');
  assert_equals(localStorage.nonexistent, undefined);
  localStorage.clear();
}, 'named and indexed properties are items');

test(() => {
  localStorage.clear();
  localStorage.setItem('length', 'L');
  localStorage.setItem('getItem', 'G');
  // Built-in members win over items (Storage has no [LegacyOverrideBuiltIns]): items stay reachable through getItem().
  assert_equals(typeof localStorage.length, 'number');
  assert_equals(typeof localStorage.getItem, 'function');
  assert_equals(Storage.prototype.getItem.call(localStorage, 'length'), 'L');
  Object.defineProperty(localStorage, 'dd', {value: 7, configurable: true});
  assert_equals(localStorage.getItem('dd'), '7');
  localStorage.clear();
}, 'items that share names with built-in members');

test(() => {
  localStorage.clear();
  sessionStorage.clear();
  sessionStorage.setItem('s', '1');
  assert_equals(localStorage.getItem('s'), null);
  localStorage.setItem('l', '1');
  assert_equals(sessionStorage.getItem('l'), null);
  sessionStorage.clear();
  localStorage.clear();
}, 'localStorage and sessionStorage are separate areas');

test(() => {
  // Chrome: the quota is 5 Mi code units of key plus value; 'k' holds a value of 5,242,879 and no more.
  localStorage.clear();
  const room = 5 * 1024 * 1024 - 2;
  localStorage.setItem('k', 'x'.repeat(room + 1));
  assert_equals(localStorage.getItem('k').length, room + 1);
  localStorage.clear();
  assert_throws_dom('QuotaExceededError', () => localStorage.setItem('k', 'x'.repeat(room + 2)));
  assert_equals(localStorage.length, 0);
  try { localStorage.setItem('k', 'x'.repeat(room + 2)); } catch (e) {
    assert_true(e instanceof DOMException);
    assert_equals(e.code, 22);
    assert_equals(e.message, "Failed to execute 'setItem' on 'Storage': Setting the value of 'k' exceeded the quota.");
  }
  localStorage.setItem('a', 'x'.repeat(room - 1000));
  assert_throws_dom('QuotaExceededError', () => localStorage.setItem('b', 'y'.repeat(2000)));
  assert_equals(localStorage.length, 1);
  localStorage.setItem('a', 'y'.repeat(room - 500));  // a replacement counts the old value out
  localStorage.setItem('\u{1F600}', '\u{1F600}');     // code units count, not code points
  localStorage.clear();
}, 'the quota in UTF-16 code units, QuotaExceededError and its message');

test(() => {
  localStorage.clear();
  const odd = 'a\u0000b\uD800';
  localStorage.setItem(odd, odd);
  assert_equals(localStorage.getItem(odd), odd);
  assert_equals(localStorage.key(0), odd);
  assert_equals(localStorage.getItem('a'), null);
  localStorage.clear();
}, 'keys and values keep NUL and lone surrogates');

// File documents are cross-origin to each other, so the second window is driven by postMessage (pages/child.html).
let nextCall = 0;
async function openChild() {
  const frame = document.createElement('iframe');
  frame.src = 'child.html';
  const ready = new Promise(resolve => addEventListener('message', function listener(e) {
    if (e.data && e.data.id === 'ready') { removeEventListener('message', listener); resolve(); }
  }));
  document.body.append(frame);
  await ready;
  return frame;
}
function callChild(frame, code) {
  const id = ++nextCall;
  return new Promise((resolve, reject) => {
    addEventListener('message', function listener(e) {
      if (!e.data || e.data.id !== id) return;
      removeEventListener('message', listener);
      if ('error' in e.data) reject(new Error(e.data.error)); else resolve(e.data.result);
    });
    frame.contentWindow.postMessage({id, code}, '*');
  });
}

promise_test(async () => {
  localStorage.clear();
  sessionStorage.clear();
  const frame = await openChild();
  // The same Page, a different file: document: the same storage key, so the same area (sessionStorage is separate per
  // browsing context, but a child frame shares its top-level context's session storage).
  localStorage.setItem('from-parent', 'p');
  assert_equals(await callChild(frame, "localStorage.getItem('from-parent')"), 'p');
  assert_equals(await callChild(frame, "localStorage.setItem('from-child', 'hello'); localStorage.length"), 2);
  assert_equals(localStorage.getItem('from-child'), 'hello');
  assert_throws_dom('SecurityError', () => frame.contentWindow.localStorage, 'the window itself is cross-origin');
  frame.remove();
  localStorage.clear();
}, 'a second file: document of the Page shares localStorage');

promise_test(async t => {
  localStorage.clear();
  sessionStorage.clear();
  const frame = await openChild();
  let own = 0;
  addEventListener('storage', () => own++);
  await callChild(frame, "localStorage.length");  // the child's Storage object exists: it can receive events
  await callChild(frame, "sessionStorage.length");
  localStorage.setItem('ev', '1');
  localStorage.setItem('ev', '1');  // unchanged: no event
  localStorage.setItem('ev', '2');
  localStorage.removeItem('ev');
  localStorage.removeItem('ev');    // absent: no event
  localStorage.clear();             // empty: no event
  localStorage.setItem('c', '1');
  localStorage.clear();
  sessionStorage.setItem('sess', '1');
  await new Promise(resolve => setTimeout(resolve, 20));
  assert_equals(own, 0, 'the writing window gets no event');
  const received = await callChild(frame, "events.splice(0)");
  assert_equals(received.length, 6);
  const [e0, e1, e2, e3, e4, e5] = received;
  assert_equals(e0.key, 'ev');
  assert_equals(e0.oldValue, null);
  assert_equals(e0.newValue, '1');
  assert_equals(e0.url, location.href);
  assert_true(e0.local && !e0.session, 'the event carries the receiver\'s own localStorage');
  assert_equals(e1.oldValue, '1');
  assert_equals(e1.newValue, '2');
  assert_equals(e2.key, 'ev');
  assert_equals(e2.oldValue, '2');
  assert_equals(e2.newValue, null);
  assert_equals(e3.key, 'c');
  assert_equals(e4.key, null, 'clear() reports a null key');
  assert_equals(e4.oldValue, null);
  assert_equals(e4.newValue, null);
  assert_equals(e5.key, 'sess');
  assert_true(e5.session && !e5.local, 'sessionStorage events carry the receiver\'s sessionStorage');
  // And the other way round: the child's changes reach this window, which has used localStorage.
  const mine = [];
  addEventListener('storage', e => mine.push(e));
  await callChild(frame, "localStorage.setItem('back', 'x')");
  await new Promise(resolve => setTimeout(resolve, 20));
  assert_equals(mine.length, 1);
  assert_equals(mine[0].key, 'back');
  assert_equals(mine[0].storageArea, localStorage);
  assert_true(mine[0].url.endsWith('child.html'));
  assert_true(mine[0] instanceof StorageEvent);
  assert_equals(mine[0].bubbles, false);
  assert_equals(mine[0].cancelable, false);
  frame.remove();
  localStorage.clear();
  sessionStorage.clear();
}, 'storage events reach the other windows of the Page and not the writer');

test(() => {
  const e = new StorageEvent('storage', {key: 'k', oldValue: 'o', newValue: 'n', url: 'u', storageArea: localStorage});
  assert_equals(e.key, 'k');
  assert_equals(e.storageArea, localStorage);
  const d = new StorageEvent('storage');
  assert_equals(d.key, null);
  assert_equals(d.url, '');
  assert_equals(d.storageArea, null);
}, 'the StorageEvent constructor');

promise_test(async () => {
  assert_equals(Object.prototype.toString.call(navigator.storage), '[object StorageManager]');
  assert_equals(navigator.storage, navigator.storage);
  assert_equals(await navigator.storage.persisted(), false);
  assert_equals(await navigator.storage.persist(), false);
  localStorage.clear();
  const before = await navigator.storage.estimate();
  assert_equals(typeof before.usage, 'number');
  assert_equals(typeof before.quota, 'number');
  assert_true(before.quota > 0);
  localStorage.setItem('size', 'x'.repeat(1000));
  const after = await navigator.storage.estimate();
  assert_true(after.usage >= before.usage + 2000, 'usage counts the stored bytes: ' + before.usage + ' -> ' + after.usage);
  localStorage.clear();
}, 'navigator.storage');

test(() => {
  // Storage keeps working while many keys come and go, and the order of keys is stable.
  localStorage.clear();
  for (let i = 0; i < 300; i++) localStorage.setItem('k' + i, 'v' + i);
  for (let i = 0; i < 300; i += 3) localStorage.removeItem('k' + i);
  assert_equals(localStorage.length, 200);
  assert_equals(localStorage.key(0), 'k1');
  assert_equals(localStorage.key(199), 'k299');
  assert_equals(localStorage.getItem('k150'), null);
  assert_equals(localStorage.getItem('k151'), 'v151');
  localStorage.clear();
}, 'removals keep the remaining keys addressable');
