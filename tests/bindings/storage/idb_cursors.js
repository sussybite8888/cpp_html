// IndexedDB 3 §4.9-§4.10: cursors over object stores and indexes: directions, ranges, continue, continuePrimaryKey,
// advance, update, delete, key cursors and the errors around them. Walks and orders are Chrome 157's
// (tests/probes/webapi-storage-idb/indexeddb.js).
let counter = 0;
const nameOf = () => 'cursor-db-' + (++counter);
function openDb(name, upgrade) {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(name, 1);
    request.onupgradeneeded = () => upgrade(request.result, request.transaction);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}
const req = r => new Promise((res, rej) => { r.onsuccess = () => res(r.result); r.onerror = e => { e.preventDefault(); rej(r.error); }; });
const txDone = tx => new Promise((res, rej) => { tx.addEventListener('complete', () => res()); tx.addEventListener('abort', () => rej(tx.error)); });
async function withData(t) {
  const name = nameOf();
  const db = await openDb(name, d => {
    const s = d.createObjectStore('s', {keyPath: 'id'});
    s.createIndex('byX', 'x');
    s.createIndex('byY', 'y', {unique: true});
  });
  t.add_cleanup(() => { db.close(); indexedDB.deleteDatabase(name); });
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  for (const [id, x] of [[1, 'a'], [2, 'b'], [3, 'a'], [4, 'c'], [5, 'b'], [6, 'a']]) s.put({id, x, y: id * 10});
  await txDone(tx);
  return db;
}
// Walks a cursor request to its end collecting `pick(cursor)`; `step(cursor)` moves it (default continue()).
function walk(request, pick, step) {
  const out = [];
  return new Promise((resolve, reject) => {
    request.onsuccess = () => {
      const cursor = request.result;
      if (!cursor) return resolve(out);
      out.push(pick(cursor));
      (step || (c => c.continue()))(cursor);
    };
    request.onerror = () => reject(request.error);
  });
}

promise_test(async t => {
  const db = await withData(t);
  const tx = db.transaction('s');
  const s = tx.objectStore('s');
  const request = s.openCursor();
  assert_equals(Object.prototype.toString.call(request), '[object IDBRequest]');
  assert_equals(request.source, s);
  const details = [];
  const keys = await walk(request, c => {
    if (!details.length) details.push(Object.prototype.toString.call(c), c.direction, c.source === s, c.request === request, c.key, c.primaryKey, c.value.id);
    return c.key;
  });
  assert_equals(keys.join(), '1,2,3,4,5,6');
  assert_equals(JSON.stringify(details), JSON.stringify(['[object IDBCursorWithValue]', 'next', true, true, 1, 1, 1]));
  assert_equals(request.result, null);
  assert_equals(request.readyState, 'done');
  assert_equals(JSON.stringify(Object.getOwnPropertyNames(IDBCursor.prototype).sort()), JSON.stringify(['advance', 'constructor', 'continue', 'continuePrimaryKey', 'delete', 'direction', 'key', 'primaryKey', 'request', 'source', 'update']));
  assert_equals(JSON.stringify(Object.getOwnPropertyNames(IDBCursorWithValue.prototype).sort()), JSON.stringify(['constructor', 'value']));
}, 'a store cursor visits every record in key order');

promise_test(async t => {
  const db = await withData(t);
  const s = db.transaction('s').objectStore('s');
  assert_equals((await walk(s.openCursor(IDBKeyRange.bound(2, 4)), c => c.key)).join(), '2,3,4');
  assert_equals((await walk(s.openCursor(IDBKeyRange.bound(2, 4, true, true)), c => c.key)).join(), '3');
  assert_equals((await walk(s.openCursor(IDBKeyRange.lowerBound(5)), c => c.key)).join(), '5,6');
  assert_equals((await walk(s.openCursor(3), c => c.key)).join(), '3');
  assert_equals((await walk(s.openCursor(null, 'prev'), c => c.key)).join(), '6,5,4,3,2,1');
  assert_equals((await walk(s.openCursor(IDBKeyRange.upperBound(3), 'prev'), c => c.key)).join(), '3,2,1');
  assert_equals((await walk(s.openCursor(null, 'nextunique'), c => c.key)).join(), '1,2,3,4,5,6');
  assert_equals((await walk(s.openCursor(IDBKeyRange.lowerBound(99)), c => c.key)).join(), '');
  const keyCursor = s.openKeyCursor(IDBKeyRange.bound(2, 4), 'prev');
  const seen = await walk(keyCursor, c => [c.key, Object.prototype.toString.call(c), 'value' in c]);
  assert_equals(JSON.stringify(seen), JSON.stringify([[4, '[object IDBCursor]', false], [3, '[object IDBCursor]', false], [2, '[object IDBCursor]', false]]));
}, 'ranges and directions on a store');

promise_test(async t => {
  const db = await withData(t);
  const s = db.transaction('s').objectStore('s');
  assert_equals((await walk(s.openCursor(), c => c.key, c => c.advance(2))).join(), '1,3,5');
  assert_equals((await walk(s.openCursor(), c => c.key, c => c.continue(c.key === 1 ? 4 : undefined))).join(), '1,4,5,6');
  assert_equals((await walk(s.openCursor(null, 'prev'), c => c.key, c => c.continue(c.key === 6 ? 3 : undefined))).join(), '6,3,2,1');
  const c = await req(s.openCursor());
  assert_throws_dom('DataError', () => c.continue(0), 'a key before the position');
  assert_throws_dom('DataError', () => c.continue(1), 'the position itself');
  assert_throws_js(TypeError, () => c.advance(0));
  assert_throws_dom('DataError', () => c.continue({}));
  c.continue();
  assert_throws_dom('InvalidStateError', () => c.continue(), 'while the previous continue is pending');
  assert_throws_dom('InvalidStateError', () => c.advance(1));
  try { c.advance(1); } catch (e) { assert_equals(e.name, 'InvalidStateError'); }
  assert_equals(c.key, undefined, 'no position while iterating');
}, 'continue() and advance()');

promise_test(async t => {
  const db = await withData(t);
  const ix = db.transaction('s').objectStore('s').index('byX');
  assert_equals(Object.prototype.toString.call(ix), '[object IDBIndex]');
  const seen = (dir, range) => walk(ix.openCursor(range, dir), c => c.key + ':' + c.primaryKey).then(a => a.join(' '));
  assert_equals(await seen('next'), 'a:1 a:3 a:6 b:2 b:5 c:4');
  assert_equals(await seen('nextunique'), 'a:1 b:2 c:4');
  assert_equals(await seen('prev'), 'c:4 b:5 b:2 a:6 a:3 a:1');
  assert_equals(await seen('prevunique'), 'c:4 b:2 a:1');
  assert_equals(await seen('next', IDBKeyRange.bound('a', 'b', true, false)), 'b:2 b:5');
  assert_equals(await seen('prev', IDBKeyRange.bound('a', 'b', false, true)), 'a:6 a:3 a:1');
  const c = ix.openCursor();
  const cp = await walk(c, cc => cc.key + ':' + cc.primaryKey, cc => cc.key === 'a' && cc.primaryKey === 1 ? cc.continuePrimaryKey('b', 5) : cc.continue());
  assert_equals(cp.join(' '), 'a:1 b:5 c:4');
  const first = await req(ix.openCursor());
  assert_equals(first.source, ix);
  assert_equals(first.value.id, 1);
  assert_throws_dom('DataError', () => first.continuePrimaryKey('a', 1));
  assert_throws_dom('DataError', () => first.continuePrimaryKey('a', 0));
  const unique = await req(ix.openCursor(null, 'nextunique'));
  assert_throws_dom('InvalidAccessError', () => unique.continuePrimaryKey('b', 1));
  const storeCursor = await req(db.transaction('s').objectStore('s').openCursor());
  assert_throws_dom('InvalidAccessError', () => storeCursor.continuePrimaryKey(1, 1));
  const keyOnly = await walk(db.transaction('s').objectStore('s').index('byX').openKeyCursor(), cc => [cc.key, cc.primaryKey, 'value' in cc].join());
  assert_equals(keyOnly[0], 'a,1,false');
}, 'index cursors: directions, unique, continuePrimaryKey');

promise_test(async t => {
  const db = await withData(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const cursorRequest = s.openCursor();
  const log = [];
  await new Promise(resolve => {
    cursorRequest.onsuccess = () => {
      const c = cursorRequest.result;
      if (!c) return resolve();
      if (c.key === 2) {
        const u = c.update({id: 2, x: 'changed', y: 22});
        assert_equals(u.source, c);
        u.onsuccess = () => log.push(['updated', u.result]);
        const d = c.delete();
        d.onsuccess = () => log.push(['deleted', d.result]);
      }
      if (c.key === 3) {
        assert_throws_dom('DataError', () => c.update({id: 99, x: 'bad', y: 1}), 'the key must stay the same');
        assert_throws_dom('DataError', () => c.update({x: 'no key'}));
      }
      c.continue();
    };
  });
  assert_equals(JSON.stringify(log), JSON.stringify([['updated', 2], ['deleted', undefined]]));
  const rest = await req(s.getAll());
  assert_equals(rest.map(r => r.id).join(), '1,3,4,5,6');
  // The index followed the change: byX has no 'b':2 any more, and 'changed' never stuck (the record was deleted).
  assert_equals((await req(s.index('byX').getAllKeys('b'))).join(), '5');
  assert_equals((await req(s.index('byX').getAllKeys('changed'))).length, 0);
  await txDone(tx);
}, 'update() and delete() through a cursor keep the indexes in step');

promise_test(async t => {
  const db = await withData(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  // Records added or removed during the walk are seen or skipped, like a live view.
  const seen = [];
  await new Promise(resolve => {
    const r = s.openCursor();
    r.onsuccess = () => {
      const c = r.result;
      if (!c) return resolve();
      seen.push(c.key);
      if (c.key === 1) { s.put({id: 10, x: 'z', y: 100}); s.delete(3); }
      c.continue();
    };
  });
  assert_equals(seen.join(), '1,2,4,5,6,10');
  await txDone(tx);
}, 'a cursor sees changes made during the walk');

promise_test(async t => {
  const db = await withData(t);
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const c = await req(s.openKeyCursor());
  assert_throws_dom('InvalidStateError', () => c.update({}), 'a key cursor has no value to update');
  assert_throws_dom('InvalidStateError', () => c.delete());
  const ro = db.transaction('s').objectStore('s');
  const cursor = await req(ro.openCursor());
  assert_throws_dom('ReadOnlyError', () => cursor.update(cursor.value));
  assert_throws_dom('ReadOnlyError', () => cursor.delete());
  assert_equals(await req(ro.openCursor(IDBKeyRange.lowerBound(99))), null);
}, 'cursor operations that are not allowed');

promise_test(async t => {
  const db = await withData(t);
  const tx = db.transaction('s');
  const request = tx.objectStore('s').openCursor();
  const c = await req(request);
  await new Promise(r => setTimeout(r, 10));  // the transaction is over
  assert_throws_dom('TransactionInactiveError', () => c.continue());
  assert_equals(c.request, request, 'the cursor still names its request');
}, 'a cursor on a finished transaction');

promise_test(async t => {
  const db = await withData(t);
  const s = db.transaction('s').objectStore('s');
  const c = await req(s.openCursor(IDBKeyRange.bound(2, 2)));
  assert_true(c.value === c.value, 'the value is one object per position');
  assert_true(c.key === c.key);
  const v = c.value;
  c.continue();
  assert_equals(c.value, undefined, 'no value while the next step is pending');
  await new Promise(r => c.request.addEventListener('success', r));
  assert_equals(c.request.result, null);
  assert_equals(v.id, 2);
}, 'cursor attributes at a position and past the end');
