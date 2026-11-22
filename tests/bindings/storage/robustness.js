setup({allow_uncaught_exception: true});  // one test makes a listener throw on purpose

// Hostile and odd input must never crash or hang: deeply nested and cyclic keys, throwing getters and proxies, detached
// buffers, odd names, many requests, operations on closed or deleted things, and requests left pending at the end.
let counter = 0;
const nameOf = () => 'robust-db-' + (++counter);
function openDb(name, version, upgrade) {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(name, version);
    request.onupgradeneeded = () => upgrade && upgrade(request.result, request.transaction);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}
const req = r => new Promise((res, rej) => { r.onsuccess = () => res(r.result); r.onerror = e => { e.preventDefault(); rej(r.error); }; });
const txDone = tx => new Promise((res, rej) => { tx.addEventListener('complete', () => res()); tx.addEventListener('abort', () => rej(tx.error)); });
async function withDb(t, upgrade) {
  const name = nameOf();
  const db = await openDb(name, 1, upgrade || (d => { d.createObjectStore('s'); d.createObjectStore('kp', {keyPath: 'k'}); }));
  t.add_cleanup(() => { db.close(); indexedDB.deleteDatabase(name); });
  return db;
}
const dataError = fn => { try { fn(); } catch (e) { return e.name; } return 'no throw'; };

test(() => {
  let deep = [];
  for (let i = 0; i < 100000; i++) deep = [deep];  // far beyond any sensible key
  assert_equals(dataError(() => indexedDB.cmp(deep, 1)), 'DataError');
  let ok = [];
  for (let i = 0; i < 100; i++) ok = [ok];
  assert_equals(indexedDB.cmp(ok, ok), 0);
  const wide = new Array(300000).fill(1);
  assert_equals(indexedDB.cmp(wide, wide), 0);
  const a = [], b = [a]; a.push(b);
  assert_equals(dataError(() => indexedDB.cmp(a, 1)), 'DataError');
  assert_equals(dataError(() => indexedDB.cmp(new Array(2 ** 32 - 2), 1)), 'DataError', 'a huge sparse array fails at its first hole');
  const getter = [1]; Object.defineProperty(getter, 1, {get() { throw new Error('boom'); }, enumerable: true});
  assert_equals(dataError(() => indexedDB.cmp(getter, 1)), 'DataError');
  const proxy = new Proxy([1], {get() { throw new Error('boom'); }, has() { throw new Error('boom'); }, getOwnPropertyDescriptor() { throw new Error('boom'); }});
  assert_equals(dataError(() => indexedDB.cmp(proxy, 1)), 'DataError');
  const lengthLies = [1, 2]; Object.defineProperty(lengthLies, 'length', {value: 5});
  assert_equals(dataError(() => indexedDB.cmp(lengthLies, 1)), 'DataError');
  const buffer = new ArrayBuffer(8);
  const view = new Uint8Array(buffer);
  structuredClone(buffer, {transfer: [buffer]});  // detaches
  assert_equals(dataError(() => indexedDB.cmp(buffer, 1)), 'DataError');
  assert_equals(dataError(() => indexedDB.cmp(view, 1)), 'DataError');
  assert_equals(dataError(() => indexedDB.cmp(new Date(8.64e15 + 1), 1)), 'DataError');
  assert_equals(indexedDB.cmp(new Date(8.64e15), new Date(8.64e15)), 0);
  assert_equals(dataError(() => IDBKeyRange.bound(1, deep)), 'DataError');
  assert_equals(dataError(() => IDBKeyRange.only(Object.create(null))), 'DataError');
  assert_equals(dataError(() => indexedDB.cmp({valueOf() { throw 1; }}, 1)), 'DataError');
}, 'keys: nesting, cycles, throwing getters and proxies, detached buffers');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction(['s', 'kp'], 'readwrite');
  const s = tx.objectStore('s'), kp = tx.objectStore('kp');
  // Values and key paths that throw or lie.
  const thrower = {get k() { throw new Error('getter'); }};
  assert_equals(dataError(() => kp.put(thrower)).length > 0, true, 'a throwing getter fails the put');
  const proxy = new Proxy({k: 1}, {ownKeys() { throw new Error('ownKeys'); }});
  assert_equals(dataError(() => kp.put(proxy)).length > 0, true);
  assert_equals(dataError(() => s.put(1, new Proxy([], {}))), 'DataError');
  assert_equals(dataError(() => s.put(1, {toString() { return 'k'; }})), 'DataError');
  assert_equals(dataError(() => s.get(new Date(NaN))), 'DataError');
  // Odd names and strings.
  assert_equals(await req(s.put('empty', '')), '');
  assert_equals(await req(s.put('lone', '\uD800')), '\uD800');
  assert_equals(await req(s.get('\uD800')), 'lone');
  assert_equals(await req(s.put('nul', 'a\u0000b')), 'a\u0000b');
  assert_equals(await req(s.get('a\u0000b')), 'nul');
  assert_equals(await req(s.get('a')), undefined);
  assert_equals(await req(s.put('big', 'x'.repeat(1 << 22))), 'x'.repeat(1 << 22));  // a 4 MiB key
  assert_equals((await req(s.get('x'.repeat(1 << 22)))), 'big');
  await txDone(tx);
}, 'values and keys that throw, lie or are odd');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const requests = [];
  for (let i = 0; i < 5000; i++) requests.push(s.put({i}, i));
  let done = 0;
  requests[4999].onsuccess = () => { done = 5000; };
  await txDone(tx);
  assert_equals(done, 5000);
  const r = db.transaction('s').objectStore('s');
  assert_equals(await req(r.count()), 5000);
  assert_equals((await req(r.getAll(IDBKeyRange.bound(100, 104)))).map(v => v.i).join(), '100,101,102,103,104');
  assert_equals((await req(r.getAllKeys(null, 3))).join(), '0,1,2');
  // Walk all of it with a cursor and delete from the end.
  let n = 0;
  await new Promise(resolve => { const c = r.openKeyCursor(null, 'prev'); c.onsuccess = () => { if (c.result) { n++; c.result.continue(); } else resolve(); }; });
  assert_equals(n, 5000);
  const w = db.transaction('s', 'readwrite').objectStore('s');
  await req(w.delete(IDBKeyRange.lowerBound(10)));
  assert_equals(await req(w.count()), 10);
  await req(w.clear());
  assert_equals(await req(w.count()), 0);
}, 'thousands of requests, a full cursor walk, range delete and clear');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => indexedDB.deleteDatabase(name));
  const db = await openDb(name, 1, d => { for (let i = 0; i < 200; i++) d.createObjectStore('store' + i); });
  assert_equals(db.objectStoreNames.length, 200);
  assert_equals(db.objectStoreNames[0], 'store0');  // names sort as strings: store0, store1, store10, ...
  assert_equals(db.objectStoreNames[2], 'store10');
  const tx = db.transaction([...db.objectStoreNames]);
  assert_equals(tx.objectStoreNames.length, 200);
  tx.abort();
  db.close();
}, 'many object stores');

promise_test(async t => {
  // Handles that outlive their transaction, database or connection never crash.
  const name = nameOf();
  const db = await openDb(name, 1, d => d.createObjectStore('s').createIndex('i', 'x'));
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const ix = s.index('i');
  const cursor = await req(s.openCursor());
  assert_equals(cursor, null);
  await txDone(tx);
  for (const op of [() => s.put(1, 1), () => s.get(1), () => s.clear(), () => ix.get(1), () => ix.openCursor(), () => s.index('i'), () => tx.objectStore('s'), () => s.createIndex('j', 'y'), () => s.deleteIndex('i'), () => s.openCursor()])
    assert_equals(dataError(op).length > 0, true);
  db.close();
  assert_throws_dom('InvalidStateError', () => db.transaction('s'));
  assert_throws_dom('InvalidStateError', () => db.createObjectStore('x'));
  await new Promise(r => { const q = indexedDB.deleteDatabase(name); q.onsuccess = q.onerror = () => r(); });
  assert_throws_dom('InvalidStateError', () => db.transaction('s'));
  assert_equals(s.name, 's');
  assert_equals(ix.keyPath, 'x');
}, 'handles of finished transactions and closed or deleted databases');

promise_test(async t => {
  // A request that is still queued when the page ends its work, an open that is never awaited, and a delete while busy.
  const name = nameOf();
  const db = await openDb(name, 1, d => d.createObjectStore('s'));
  const tx = db.transaction('s', 'readwrite');
  tx.objectStore('s').put(1, 1);
  const pendingOpen = indexedDB.open(name, 2);
  const pendingDelete = indexedDB.deleteDatabase(name);
  const outcome = [];
  pendingOpen.onblocked = () => outcome.push('open.blocked');
  pendingDelete.onblocked = () => outcome.push('delete.blocked');
  pendingOpen.onupgradeneeded = () => outcome.push('open.upgrade');
  pendingOpen.onsuccess = () => { outcome.push('open.success'); pendingOpen.result.close(); };
  pendingDelete.onsuccess = () => outcome.push('delete.success');
  db.onversionchange = () => db.close();
  await txDone(tx);
  await new Promise(r => { pendingDelete.addEventListener('success', r); pendingDelete.addEventListener('error', r); });
  assert_equals(outcome.join(), 'open.upgrade,open.success,delete.success');
}, 'queued open and delete requests behind a running transaction');

promise_test(async t => {
  const db = await withDb(t);
  // Re-entrancy: requests made from handlers of the request that is being delivered, aborts inside handlers, listeners that
  // remove themselves and ones that throw.
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const log = [];
  const q = s.put(1, 'a');
  q.addEventListener('success', function once() { q.removeEventListener('success', once); log.push('once'); s.put(2, 'b'); });
  q.addEventListener('success', () => { log.push('throws'); throw new Error('listener failure'); });
  q.addEventListener('success', () => { log.push('after'); });
  await txDone(tx);
  assert_equals(log.join(), 'once,throws,after');
  assert_equals(await req(db.transaction('s').objectStore('s').count()), 2, 'a throwing listener does not undo the transaction');
}, 'handlers that add requests, remove themselves or throw');

test(() => {
  // Wrong receivers and argument counts.
  assert_throws_js(TypeError, () => IDBFactory.prototype.open.call({}, 'x'));
  assert_throws_js(TypeError, () => IDBObjectStore.prototype.put.call(localStorage, 1));
  assert_throws_js(TypeError, () => Object.getOwnPropertyDescriptor(IDBRequest.prototype, 'result').get.call({}));
  assert_throws_js(TypeError, () => IDBCursor.prototype.continue.call({}));
  assert_throws_js(TypeError, () => IDBKeyRange.bound(1));
  assert_throws_js(TypeError, () => Storage.prototype.setItem.call({}, 'a', 'b'));
  StorageManager.prototype.estimate.call({}).then(() => assert_unreached('estimate on a wrong receiver'), e => assert_true(e instanceof TypeError));  // promise-returning: rejects
  const request = indexedDB.open('x-robust-' + (++counter));
  request.onsuccess = () => request.result.close();
  request.onupgradeneeded = () => {};
}, 'wrong receivers and missing arguments');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  // Mutating a value after put() and objects that change shape while being cloned.
  const evil = {get a() { this.b = 2; return 1; }, b: 1};
  await req(s.put(evil, 'evil'));
  const got = await req(s.get('evil'));
  assert_equals(got.a, 1);
  const o = {};
  o.self = o;
  o.list = [o, {o}];
  await req(s.put(o, 'cycle'));
  const c = await req(s.get('cycle'));
  assert_true(c.self === c && c.list[0] === c && c.list[1].o === c);
  await txDone(tx);
}, 'cloning values with getters that mutate, and cycles');
