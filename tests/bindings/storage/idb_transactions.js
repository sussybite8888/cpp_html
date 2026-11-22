// IndexedDB 3 §4.6 and §3.4: transactions, request ordering, auto-commit, the active state, scheduling, abort and error
// propagation. Event orders are Chrome 157's (tests/probes/webapi-storage-idb/indexeddb.js).
let counter = 0;
const nameOf = () => 'tx-db-' + (++counter);
const wait = ms => new Promise(r => setTimeout(r, ms));
function openDb(name, version, upgrade) {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(name, version);
    request.onupgradeneeded = () => upgrade(request.result, request.transaction);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}
const req = r => new Promise((res, rej) => { r.onsuccess = () => res(r.result); r.onerror = e => { e.preventDefault(); rej(r.error); }; });
const txDone = tx => new Promise((res, rej) => { tx.addEventListener('complete', () => res()); tx.addEventListener('abort', () => rej(tx.error || new DOMException('aborted', 'AbortError'))); });
async function withDb(t, upgrade) {
  const name = nameOf();
  const db = await openDb(name, 1, upgrade || (d => { d.createObjectStore('s'); d.createObjectStore('t'); }));
  t.add_cleanup(() => { db.close(); indexedDB.deleteDatabase(name); });
  return db;
}

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction(['s', 't'], 'readwrite', {durability: 'relaxed'});
  assert_equals(Object.prototype.toString.call(tx), '[object IDBTransaction]');
  assert_equals(tx.mode, 'readwrite');
  assert_equals(tx.durability, 'relaxed');
  assert_equals(tx.db, db);
  assert_equals(tx.error, null);
  assert_array_equals([...tx.objectStoreNames], ['s', 't']);
  assert_equals(tx.objectStore('s'), tx.objectStore('s'));
  assert_equals(JSON.stringify(Object.getOwnPropertyNames(IDBTransaction.prototype).sort()), JSON.stringify(['abort', 'commit', 'constructor', 'db', 'durability', 'error', 'mode', 'objectStore', 'objectStoreNames', 'onabort', 'oncomplete', 'onerror']));
  assert_equals(db.transaction('s').mode, 'readonly');
  assert_equals(db.transaction('s').durability, 'default');
  assert_equals(db.transaction(['s', 's']).objectStoreNames.length, 1);
  assert_throws_dom('InvalidAccessError', () => db.transaction([]));
  assert_throws_dom('NotFoundError', () => db.transaction('nope'));
  assert_throws_js(TypeError, () => db.transaction('s', 'versionchange'));
  assert_throws_js(TypeError, () => db.transaction('s', 'bogus'));
  assert_throws_js(TypeError, () => db.transaction('s', 'readonly', {durability: 'bad'}));
  try { db.transaction([]); } catch (e) { assert_equals(e.message, "Failed to execute 'transaction' on 'IDBDatabase': The storeNames parameter was empty."); }
  try { db.transaction('nope'); } catch (e) { assert_equals(e.message, "Failed to execute 'transaction' on 'IDBDatabase': One of the specified object stores was not found."); }
  assert_throws_dom('NotFoundError', () => tx.objectStore('nope'));
  tx.abort();
}, 'transaction() and the IDBTransaction attributes');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const order = [];
  tx.oncomplete = () => order.push('complete');
  s.put(1, 'a').onsuccess = e => order.push(['a', e.type, e.bubbles, e.cancelable, tx.mode]);
  s.put(2, 'b').onsuccess = () => order.push('b');
  s.get('a').onsuccess = e => order.push(['get', e.target.result]);
  s.get('b').onsuccess = e => order.push(['get', e.target.result]);
  await txDone(tx);
  assert_equals(JSON.stringify(order), JSON.stringify([['a', 'success', false, false, 'readwrite'], 'b', ['get', 1], ['get', 2], 'complete']));
}, 'requests run in the order they were made; complete comes last');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const results = [];
  // The transaction stays active in the success callback, and across microtasks started there.
  s.put(1, 'a').onsuccess = async () => {
    s.put(2, 'b').onsuccess = () => { results.push('inner'); };
    await Promise.resolve();
    s.put(3, 'c');  // still active after an await
    results.push('after await');
  };
  await txDone(tx);
  assert_equals(results.join(), 'after await,inner');
  const check = db.transaction('s').objectStore('s').count();
  assert_equals(await req(check), 3);
}, 'a transaction is active in success handlers and their microtasks');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  await wait(10);  // a later task: the transaction is no longer active (and, with nothing queued, has committed)
  try { s.put(1, 1); assert_unreached('put on an inactive transaction'); } catch (e) {
    assert_equals(e.name, 'TransactionInactiveError');
    assert_equals(e.message, "Failed to execute 'put' on 'IDBObjectStore': The transaction has finished.");
  }
  assert_throws_dom('InvalidStateError', () => tx.objectStore('s'));
  // Inactive but not finished: a transaction that waits behind another one with a long chain of requests.
  const blocker = db.transaction('s', 'readwrite');
  let more = 40;
  const chain = () => { blocker.objectStore('s').get(1).onsuccess = () => { if (--more > 0) chain(); }; };
  chain();
  const waiting = db.transaction('s', 'readwrite');
  const ws = waiting.objectStore('s');
  ws.put(1, 'w');
  await wait(0);
  assert_throws_dom('TransactionInactiveError', () => ws.put(2, 'w2'));
  try { ws.put(2, 'w2'); } catch (e) { assert_equals(e.message, "Failed to execute 'put' on 'IDBObjectStore': The transaction is not active."); }
  await txDone(waiting);
}, 'requests on an inactive or finished transaction throw TransactionInactiveError');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const order = [];
  tx.oncomplete = () => order.push('complete');
  tx.onabort = () => order.push('abort');
  tx.onerror = () => order.push('tx.error');
  db.onabort = () => order.push('db.abort');
  db.onerror = () => order.push('db.error');
  s.put(1, 'a').onsuccess = e => order.push(['s1', e.target.constructor.name]);
  const r2 = s.add(1, 'a');
  r2.onerror = e => order.push(['e2', e.bubbles, e.cancelable]);
  r2.onsuccess = () => order.push('s2');
  s.put(2, 'b').onsuccess = () => order.push('s3');
  await new Promise(r => { const prev = tx.onabort; tx.onabort = () => { prev(); r(); }; });
  db.onabort = db.onerror = null;
  assert_equals(JSON.stringify(order), JSON.stringify([['s1', 'IDBRequest'], ['e2', true, true], 'tx.error', 'db.error', 'tx.error', 'db.error', 'abort']));
  assert_equals(tx.error.name, 'ConstraintError');
  assert_equals(tx.error.message, 'Key already exists in the object store.');
  const check = await req(db.transaction('s').objectStore('s').count());
  assert_equals(check, 0, 'the first put was undone');
}, 'an error that nobody prevents aborts the transaction: the failed request, the pending one, then abort');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const order = [];
  tx.oncomplete = () => order.push('complete');
  tx.onabort = () => order.push('abort');
  s.put(1, 'a');
  const r2 = s.add(1, 'a');
  r2.onerror = e => { order.push('e2'); e.preventDefault(); };
  s.put(2, 'b').onsuccess = () => order.push('s3');
  await txDone(tx);
  assert_equals(order.join(), 'e2,s3,complete');
  assert_equals(await req(db.transaction('s').objectStore('s').count()), 2);
}, 'preventDefault() on the error event keeps the transaction going');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const order = [];
  const q = s.put(1, 'zz');
  q.onerror = e => order.push(['req.error', q.error.name, q.error.message, e.bubbles]);
  q.onsuccess = () => order.push('req.success');
  tx.onabort = e => order.push(['abort', e.bubbles, e.cancelable, tx.error]);
  tx.abort();
  order.push('after abort()');
  await wait(20);
  assert_equals(JSON.stringify(order), JSON.stringify(['after abort()', ['req.error', 'AbortError', 'The transaction was aborted, so the request cannot be fulfilled.', true], ['abort', true, false, null]]));
  assert_equals(await req(db.transaction('s').objectStore('s').get('zz')), undefined);
}, 'abort(): events are asynchronous; pending requests fail with AbortError first');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  let completed = false;
  tx.oncomplete = () => { completed = true; };
  s.put(1, 'a');
  tx.commit();
  assert_throws_dom('TransactionInactiveError', () => s.put(2, 'b'));
  assert_throws_dom('InvalidStateError', () => tx.commit());
  await txDone(tx);
  assert_true(completed);
  assert_equals(await req(db.transaction('s').objectStore('s').get('a')), 1);
}, 'commit() ends the active period and commits once the queue drains');

promise_test(async t => {
  // Overlapping writers run one after the other; readers wait for earlier writers; disjoint scopes do not wait.
  const db = await withDb(t);
  const log = [];
  const mk = (label, stores, mode) => {
    const tx = db.transaction(stores, mode);
    const s = tx.objectStore(typeof stores === 'string' ? stores : stores[0]);
    s.count().onsuccess = () => log.push(label + '.request');
    tx.oncomplete = () => log.push(label + '.complete');
    return tx;
  };
  const w1 = mk('w1', 's', 'readwrite');
  const w2 = mk('w2', 's', 'readwrite');
  const other = mk('other', 't', 'readwrite');
  const r = mk('r', 's', 'readonly');
  await Promise.all([w1, w2, other, r].map(txDone));
  const at = label => log.indexOf(label);
  assert_true(at('w1.complete') < at('w2.request'), 'the second writer waits for the first: ' + log);
  assert_true(at('w2.complete') < at('r.request'), 'the reader waits for the earlier writer: ' + log);
  assert_true(at('other.request') < at('w1.complete'), 'a disjoint transaction runs at once: ' + log);
  assert_equals(log.length, 8);
}, 'transaction scheduling');

promise_test(async t => {
  const db = await withDb(t);
  // Two read-only transactions on one store overlap freely.
  const log = [];
  const a = db.transaction('s'), b = db.transaction('s');
  a.objectStore('s').count().onsuccess = () => log.push('a');
  b.objectStore('s').count().onsuccess = () => log.push('b');
  a.oncomplete = () => log.push('a.complete');
  b.oncomplete = () => log.push('b.complete');
  await Promise.all([txDone(a), txDone(b)]);
  assert_equals(log.join(), 'a,b,a.complete,b.complete');
}, 'read-only transactions are not ordered after each other');

promise_test(async t => {
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const result = await new Promise(resolve => {
    s.put(1, 't').onsuccess = () => setTimeout(() => { try { s.put(2, 't2'); resolve('active'); } catch (e) { resolve([e.name, e.message]); } }, 0);
  });
  assert_equals(JSON.stringify(result), JSON.stringify(['TransactionInactiveError', "Failed to execute 'put' on 'IDBObjectStore': The transaction has finished."]));
}, 'a timer callback runs outside the transaction');

promise_test(async t => {
  const db = await withDb(t);
  const events = [];
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const q = s.put(1, 'x');
  assert_equals(q.source, s);
  await req(q);
  assert_equals(q.result, 'x');
  assert_equals(q.result, 'x', 'the result is the same on every read');
  const arrayKey = s.put(1, [1, 2]);
  await req(arrayKey);
  assert_true(arrayKey.result === arrayKey.result, 'an object result is one object');
  await txDone(tx);
}, 'request attributes');

promise_test(async t => {
  // A listener added with addEventListener sees the same events, in order with the handler attribute.
  const db = await withDb(t);
  const tx = db.transaction('s', 'readwrite');
  const order = [];
  const q = tx.objectStore('s').put(1, 'x');
  q.addEventListener('success', () => order.push('listener1'));
  q.onsuccess = () => order.push('handler');
  q.addEventListener('success', () => order.push('listener2'));
  tx.addEventListener('complete', () => order.push('complete'));
  await txDone(tx);
  assert_equals(order.join(), 'listener1,handler,listener2,complete');
}, 'event handler attributes keep their position among listeners');

promise_test(async t => {
  const name = nameOf();
  const db = await openDb(name, 1, d => d.createObjectStore('s'));
  t.add_cleanup(() => indexedDB.deleteDatabase(name));
  const tx = db.transaction('s', 'readwrite');
  tx.objectStore('s').put(1, 'x');
  db.close();  // close() waits for the transaction: it still completes
  await txDone(tx);
  assert_throws_dom('InvalidStateError', () => db.transaction('s'));
  const again = await openDb(name, 1, () => {});
  assert_equals(await req(again.transaction('s').objectStore('s').get('x')), 1);
  again.close();
}, 'close() lets running transactions finish');
