// IndexedDB 3 §4.8: indexes: creation (also over existing records), key paths including arrays, unique and multiEntry
// indexes, the read operations of IDBIndex, rename and delete. Messages are Chrome 157's.
let counter = 0;
const nameOf = () => 'index-db-' + (++counter);
function openDb(name, version, upgrade) {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(name, version);
    request.onupgradeneeded = e => upgrade(request.result, request.transaction, e);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}
const req = r => new Promise((res, rej) => { r.onsuccess = () => res(r.result); r.onerror = e => { e.preventDefault(); rej(r.error); }; });
const txDone = tx => new Promise((res, rej) => { tx.addEventListener('complete', () => res()); tx.addEventListener('abort', () => rej(tx.error)); });
const msg = fn => { try { fn(); } catch (e) { return e.name + ': ' + e.message; } return 'no throw'; };
async function withDb(t, upgrade, version = 1) {
  const name = nameOf();
  const db = await openDb(name, version, upgrade);
  t.add_cleanup(() => { db.close(); indexedDB.deleteDatabase(name); });
  return db;
}

promise_test(async t => {
  await withDb(t, (d, tx) => {
    const s = d.createObjectStore('kp', {keyPath: 'id'});
    s.createIndex('i1', 'x');
    s.createIndex('i2', ['x', 'y'], {multiEntry: false});
    assert_equals(msg(() => s.createIndex('i1', 'x')), "ConstraintError: Failed to execute 'createIndex' on 'IDBObjectStore': An index with the specified name already exists.");
    assert_equals(msg(() => s.createIndex('i3', ['x', 'y'], {multiEntry: true})), "InvalidAccessError: Failed to execute 'createIndex' on 'IDBObjectStore': The keyPath argument was an array and the multiEntry option is true.");
    assert_equals(msg(() => s.createIndex('i4', 'x y')), "SyntaxError: Failed to execute 'createIndex' on 'IDBObjectStore': The keyPath argument contains an invalid key path.");
    assert_throws_dom('SyntaxError', () => s.createIndex('i5', []));
    assert_equals(msg(() => s.deleteIndex('zz')), "NotFoundError: Failed to execute 'deleteIndex' on 'IDBObjectStore': The specified index was not found.");
    assert_equals(msg(() => s.index('zz')), "NotFoundError: Failed to execute 'index' on 'IDBObjectStore': The specified index was not found.");
    const ix = s.index('i1');
    assert_equals(ix.name, 'i1');
    assert_equals(ix.keyPath, 'x');
    assert_equals(ix.unique, false);
    assert_equals(ix.multiEntry, false);
    assert_equals(ix.objectStore, s);
    assert_equals(s.index('i1'), ix, 'one handle per index');
    assert_equals(Object.prototype.toString.call(ix), '[object IDBIndex]');
    assert_equals(JSON.stringify(s.index('i2').keyPath), '["x","y"]');
    assert_equals([...s.indexNames].join(), 'i1,i2');
    assert_true(s.indexNames.contains('i2'));
    ix.name = 'renamed';
    assert_equals([...s.indexNames].join(), 'i2,renamed');
    assert_equals(msg(() => { ix.name = 'i2'; }), "ConstraintError: Failed to set the 'name' property on 'IDBIndex': An index with the specified name already exists.");
    ix.name = 'i1';
    s.deleteIndex('i2');
    assert_equals([...s.indexNames].join(), 'i1');
    s.deleteIndex('i1');
    assert_throws_dom('InvalidStateError', () => ix.get(1), 'a deleted index handle refuses requests');
  });
}, 'createIndex, index(), key paths, rename and delete');

promise_test(async t => {
  const db = await withDb(t, d => {
    const s = d.createObjectStore('s', {keyPath: 'id'});
    s.createIndex('u', 'u', {unique: true});
    s.createIndex('m', 'm', {multiEntry: true});
    s.createIndex('mu', 'm', {multiEntry: true, unique: true});
    s.createIndex('ar', ['p', 'q']);
  });
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  s.put({id: 1, u: 'x', m: ['a', 'b', 'a'], p: 1, q: 2});
  const failed = await new Promise(res => {
    const q = s.put({id: 2, u: 'x', m: ['c']});
    q.onerror = e => { res([q.error.name, q.error.message]); e.preventDefault(); };
    q.onsuccess = () => res('ok');
  });
  assert_equals(JSON.stringify(failed), JSON.stringify(['ConstraintError', "Unable to add key to index 'u': at least one key does not satisfy the uniqueness requirements."]));
  assert_equals(await req(s.count()), 1, 'the failed put left nothing behind');
  assert_equals((await req(s.index('m').getAllKeys('c'))).length, 0, 'including its index entries');
  s.put({id: 3, m: 'z', p: 1});               // no 'u': not in that index; a single key for the multiEntry index
  s.put({id: 4, m: [['n']], p: 1, q: [1]});   // a nested array is itself a valid key
  s.put({id: 5, m: 5, p: new Date(2), q: 'k'});
  assert_equals((await req(s.index('m').getAllKeys())).join(), '5,1,1,3,4', 'multiEntry gives one entry per distinct array member; numbers sort before strings');
  assert_equals((await req(s.index('m').getAllKeys('a'))).join(), '1');
  assert_equals(await req(s.index('mu').count()), 5);
  assert_equals(JSON.stringify(await req(s.index('ar').getAllKeys())), '[1,4,5]', 'a compound index skips records missing a part');
  assert_equals(await req(s.index('ar').count()), 3);
  assert_equals(await req(s.index('u').count()), 1, 'records without the key path are not indexed');
  await txDone(tx);
  const tx2 = db.transaction('s', 'readwrite');
  const s2 = tx2.objectStore('s');
  await req(s2.put({id: 6, mu: 1, m: ['dup', 'dup']}));   // duplicate members count once
  await req(s2.delete(1));
  assert_equals((await req(s2.index('m').getAllKeys())).join(), '5,6,3,4', 'deleting a record removes its index entries');
  await req(s2.put({id: 3, m: 'moved', p: 1}));           // changing a record moves its entries
  assert_equals((await req(s2.index('m').getAllKeys('z'))).length, 0);
  assert_equals((await req(s2.index('m').getAllKeys('moved'))).join(), '3');
  await txDone(tx2);
}, 'unique, multiEntry and compound indexes follow the records');

promise_test(async t => {
  const db = await withDb(t, d => {
    const s = d.createObjectStore('s', {keyPath: 'id'});
    s.createIndex('byX', 'x');
  });
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  for (const [id, x] of [[1, 'a'], [2, 'b'], [3, 'a'], [4, 'c']]) s.put({id, x});
  const ix = s.index('byX');
  assert_equals(JSON.stringify(await req(ix.get('a'))), '{"id":1,"x":"a"}');
  assert_equals(await req(ix.getKey('a')), 1);
  assert_equals(await req(ix.count('a')), 2);
  assert_equals(await req(ix.count()), 4);
  assert_equals((await req(ix.getAllKeys('a'))).join(), '1,3');
  assert_equals((await req(ix.getAll('b'))).length, 1);
  assert_equals((await req(ix.getAll(IDBKeyRange.lowerBound('b'), 1))).length, 1);
  assert_equals((await req(ix.getAllKeys({direction: 'prev', count: 2}))).join(), '4,2');
  assert_equals(await req(ix.get('zz')), undefined);
  assert_equals(await req(ix.getKey('zz')), undefined);
  const records = await req(ix.getAllRecords({query: 'a'}));
  assert_equals(records.map(r => r.key + '/' + r.primaryKey + '/' + r.value.id).join(), 'a/1/1,a/3/3');
  assert_throws_dom('DataError', () => ix.get(null));
  assert_throws_dom('DataError', () => ix.getKey({}));
  assert_equals(ix.openCursor().source, ix);
  await txDone(tx);
}, 'the read operations of an index');

promise_test(async t => {
  // An index created over existing data fills from it; a unique violation aborts the upgrade (Chrome).
  const name = nameOf();
  t.add_cleanup(() => indexedDB.deleteDatabase(name));
  (await openDb(name, 1, d => { const s = d.createObjectStore('s'); s.put({v: 1}, 1); s.put({v: 2}, 2); s.put({v: 1}, 3); s.put({other: 1}, 4); })).close();
  const db = await openDb(name, 2, (d, tx) => { tx.objectStore('s').createIndex('v', 'v'); });
  assert_equals((await req(db.transaction('s').objectStore('s').index('v').getAllKeys())).join(), '1,3,2');
  db.close();
  const result = await new Promise(resolve => {
    const ev = [];
    const q = indexedDB.open(name, 3);
    q.onupgradeneeded = () => {
      const tx = q.transaction;
      tx.onabort = () => ev.push(['tx.abort', tx.error && tx.error.name, tx.error && tx.error.message]);
      tx.objectStore('s').createIndex('vu', 'v', {unique: true});
      ev.push('created');
    };
    q.onerror = () => { ev.push(['open.error', q.error.name, q.error.message]); resolve(ev); };
    q.onsuccess = () => { ev.push('success'); q.result.close(); resolve(ev); };
  });
  assert_equals(JSON.stringify(result), JSON.stringify(['created', ['tx.abort', 'ConstraintError', "Unable to add key to index 'vu': at least one key does not satisfy the uniqueness requirements."], ['open.error', 'AbortError', 'Version change transaction was aborted in upgradeneeded event handler.']]));
}, 'createIndex over existing records');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => indexedDB.deleteDatabase(name));
  (await openDb(name, 1, d => { d.createObjectStore('s').createIndex('i', 'x'); })).close();
  const log = await new Promise(resolve => {
    const ev = [];
    const q = indexedDB.open(name, 2);
    q.onupgradeneeded = () => {
      const s = q.transaction.objectStore('s');
      s.deleteIndex('i');
      ev.push([...s.indexNames].join() || '(none)');
      s.createIndex('j', 'y');
      q.transaction.abort();
    };
    q.onerror = () => {
      const again = indexedDB.open(name);
      again.onsuccess = () => { ev.push([...again.result.transaction('s').objectStore('s').indexNames].join()); again.result.close(); resolve(ev); };
    };
  });
  assert_equals(log.join('|'), '(none)|i');
}, 'an aborted upgrade restores deleted and created indexes');
