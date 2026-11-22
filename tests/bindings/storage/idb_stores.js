// IndexedDB 3 §4.7 and §2.7-§2.10: object stores, keys and key paths, key generators, the read and write operations, keys
// and key ranges, structured cloning of values. Messages are Chrome 157's (tests/probes/webapi-storage-idb/indexeddb.js).
let counter = 0;
const nameOf = () => 'store-db-' + (++counter);
function openDb(name, version, upgrade) {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(name, version);
    request.onupgradeneeded = () => upgrade(request.result, request.transaction);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}
const req = r => new Promise((res, rej) => { r.onsuccess = () => res(r.result); r.onerror = e => { e.preventDefault(); rej(r.error); }; });
const txDone = tx => new Promise((res, rej) => { tx.addEventListener('complete', () => res()); tx.addEventListener('abort', () => rej(tx.error)); });
async function withDb(t, upgrade) {
  const name = nameOf();
  const db = await openDb(name, 1, upgrade);
  t.add_cleanup(() => { db.close(); indexedDB.deleteDatabase(name); });
  return db;
}
const msg = (fn) => { try { fn(); } catch (e) { return e.name + ': ' + e.message; } return 'no throw'; };

promise_test(async t => {
  const db = await withDb(t, (d, tx) => {
    const s = d.createObjectStore('kp', {keyPath: 'id'});
    assert_equals(s.name, 'kp');
    assert_equals(s.keyPath, 'id');
    assert_equals(s.autoIncrement, false);
    assert_equals(s.indexNames.length, 0);
    assert_equals(s.transaction, tx);
    assert_equals(Object.prototype.toString.call(s), '[object IDBObjectStore]');
    assert_equals(d.createObjectStore('plain').keyPath, null);
    assert_equals(JSON.stringify(d.createObjectStore('arr', {keyPath: ['a', 'b.c']}).keyPath), '["a","b.c"]');
    const a = d.createObjectStore('auto', {autoIncrement: true});
    assert_equals(a.autoIncrement, true);
    assert_equals(d.createObjectStore('emptykp', {keyPath: ''}).keyPath, '');
    assert_equals(msg(() => d.createObjectStore('plain')), "ConstraintError: Failed to execute 'createObjectStore' on 'IDBDatabase': An object store with the specified name already exists.");
    assert_equals(msg(() => d.createObjectStore('bad', {keyPath: 'a b'})), "SyntaxError: Failed to execute 'createObjectStore' on 'IDBDatabase': The keyPath option is not a valid key path.");
    assert_throws_dom('SyntaxError', () => d.createObjectStore('bad', {keyPath: 'a..b'}));
    assert_throws_dom('SyntaxError', () => d.createObjectStore('bad', {keyPath: []}));
    assert_equals(msg(() => d.createObjectStore('bad', {keyPath: '', autoIncrement: true})), "InvalidAccessError: Failed to execute 'createObjectStore' on 'IDBDatabase': The autoIncrement option was set but the keyPath option was empty or an array.");
    assert_throws_dom('InvalidAccessError', () => d.createObjectStore('bad', {keyPath: ['a', 'b'], autoIncrement: true}));
    assert_equals(msg(() => d.deleteObjectStore('nope')), "NotFoundError: Failed to execute 'deleteObjectStore' on 'IDBDatabase': The specified object store was not found.");
    s.name = 'kp2';
    assert_equals(s.name, 'kp2');
    assert_true(d.objectStoreNames.contains('kp2'));
    assert_false(d.objectStoreNames.contains('kp'));
    s.name = 'kp';
    assert_throws_dom('ConstraintError', () => { s.name = 'plain'; });
    d.deleteObjectStore('emptykp');
    assert_false(d.objectStoreNames.contains('emptykp'));
  });
  assert_array_equals([...db.objectStoreNames], ['arr', 'auto', 'kp', 'plain']);
}, 'createObjectStore, key paths and rename');

promise_test(async t => {
  let deletedHandle;
  const db = await withDb(t, d => { deletedHandle = d.createObjectStore('gone'); d.deleteObjectStore('gone'); });
  assert_throws_dom('InvalidStateError', () => deletedHandle.get(1));
}, 'a deleted store handle refuses requests');

promise_test(async t => {
  const db = await withDb(t, d => { d.createObjectStore('plain'); d.createObjectStore('kp', {keyPath: 'id'}); });
  const tx = db.transaction(['plain', 'kp'], 'readwrite', {durability: 'relaxed'});
  assert_equals(tx.mode, 'readwrite');
  assert_equals(tx.durability, 'relaxed');
  const p = tx.objectStore('plain'), k = tx.objectStore('kp');
  assert_equals(msg(() => k.put({id: 1}, 1)), "DataError: Failed to execute 'put' on 'IDBObjectStore': The object store uses in-line keys and the key parameter was provided.");
  assert_equals(msg(() => p.put(1)), "DataError: Failed to execute 'put' on 'IDBObjectStore': The object store uses out-of-line keys and has no key generator and the key parameter was not provided.");
  assert_equals(msg(() => p.put(1, {})), "DataError: Failed to execute 'put' on 'IDBObjectStore': The parameter is not a valid key.");
  assert_equals(msg(() => p.put(() => {}, 1)).split(':')[0], 'DataCloneError');
  assert_equals(msg(() => k.put({})), "DataError: Failed to execute 'put' on 'IDBObjectStore': Evaluating the object store's key path did not yield a value.");
  assert_equals(msg(() => k.put({id: {}})), "DataError: Failed to execute 'put' on 'IDBObjectStore': Evaluating the object store's key path yielded a value that is not a valid key.");
  assert_throws_js(TypeError, () => p.get());
  assert_equals(msg(() => p.get({})), "DataError: Failed to execute 'get' on 'IDBObjectStore': The parameter is not a valid key.");
  assert_throws_dom('DataError', () => p.get(undefined));
  assert_throws_dom('DataError', () => p.get(null));
  assert_equals(msg(() => p.delete(undefined)), "DataError: Failed to execute 'delete' on 'IDBObjectStore': No key or key range specified.");
  assert_equals(msg(() => p.getAll(null, -1)).split(':')[0], 'TypeError');
  assert_equals(msg(() => p.openCursor({})).split(':')[0], 'DataError');
  assert_throws_js(TypeError, () => p.openCursor(null, 'sideways'));
  assert_equals(msg(() => p.index('x')), "NotFoundError: Failed to execute 'index' on 'IDBObjectStore': The specified index was not found.");
  assert_equals(msg(() => p.createIndex('a', 'b')), "InvalidStateError: Failed to execute 'createIndex' on 'IDBObjectStore': The database is not running a version change transaction.");
  assert_throws_dom('InvalidStateError', () => p.deleteIndex('a'));
  assert_throws_dom('InvalidStateError', () => { p.name = 'x'; });
  p.count(null); p.getAll(null, 0);  // fine
  tx.abort();
  assert_equals(msg(() => tx.abort()), "InvalidStateError: Failed to execute 'abort' on 'IDBTransaction': The transaction has finished.");
  assert_equals(msg(() => p.put(1, 1)), "TransactionInactiveError: Failed to execute 'put' on 'IDBObjectStore': The transaction has finished.");
  const ro = db.transaction('plain');
  assert_equals(msg(() => ro.objectStore('plain').put(1, 1)), "ReadOnlyError: Failed to execute 'put' on 'IDBObjectStore': The transaction is read-only.");
  assert_throws_dom('ReadOnlyError', () => ro.objectStore('plain').clear());
  assert_throws_dom('ReadOnlyError', () => ro.objectStore('plain').delete(1));
}, 'argument and state errors of the store operations');

promise_test(async t => {
  const db = await withDb(t, d => { d.createObjectStore('plain'); });
  const tx = db.transaction('plain', 'readwrite');
  const p = tx.objectStore('plain');
  const q1 = p.put({a: 1}, 'x');
  assert_equals(q1.readyState, 'pending');
  assert_equals(q1.source, p);
  assert_equals(q1.transaction, tx);
  assert_equals(Object.prototype.toString.call(q1), '[object IDBRequest]');
  assert_throws_dom('InvalidStateError', () => q1.result);
  assert_equals(await req(q1), 'x');
  assert_equals(q1.readyState, 'done');
  assert_equals(q1.error, null);
  const addDup = await new Promise(res => {
    const q = p.add(1, 'x');
    q.onerror = e => { res([q.error.name, q.error.message, e.type, e.bubbles, e.cancelable, e.target === q]); e.preventDefault(); };
    q.onsuccess = () => res('success');
  });
  assert_equals(JSON.stringify(addDup), JSON.stringify(['ConstraintError', 'Key already exists in the object store.', 'error', true, true, true]));
  const keyTypes = [];
  for (const key of [1.5, -0, 'a', new Date(0), [1, 'b'], new Uint8Array([1, 2]), new ArrayBuffer(1)])
    keyTypes.push(Object.prototype.toString.call(await req(p.put(1, key))));
  assert_equals(keyTypes.join(), '[object Number],[object Number],[object String],[object Date],[object Array],[object ArrayBuffer],[object ArrayBuffer]');
  assert_equals(await req(p.get('nope')), undefined);
  assert_equals(await req(p.get(IDBKeyRange.bound('a', 'b'))), 1);
  assert_equals(await req(p.count()), 8);
  assert_equals(await req(p.count('x')), 1);
  assert_equals(await req(p.count(IDBKeyRange.lowerBound('a'))), 5);
  assert_equals((await req(p.getAllKeys())).map(k => Object.prototype.toString.call(k)).join(), '[object Number],[object Number],[object Date],[object String],[object String],[object ArrayBuffer],[object ArrayBuffer],[object Array]');
  assert_equals(await req(p.getKey('x')), 'x');
  assert_equals(await req(p.getKey('nope')), undefined);
  assert_equals((await req(p.getAllKeys(null, 2))).length, 2);
  assert_equals((await req(p.getAll(IDBKeyRange.bound('a', 'x')))).length, 2);
  assert_equals((await req(p.getAllKeys({query: IDBKeyRange.lowerBound('a'), count: 1, direction: 'prev'}))).join(), '1,b');
  assert_equals((await req(p.getAll({direction: 'prev'}))).length, 8);
  const records = await req(p.getAllRecords({count: 2}));
  assert_equals(records.length, 2);
  assert_equals(Object.prototype.toString.call(records[0]), '[object IDBRecord]');
  assert_equals(records[0].key, records[0].primaryKey);
  assert_equals(records[0].value, 1);
  assert_equals(await req(p.delete('x')), undefined);
  assert_equals(await req(p.delete('x')), undefined);
  assert_equals(await req(p.delete(IDBKeyRange.upperBound('a'))), undefined);
  assert_equals(await req(p.count()), 3);
  assert_equals(await req(p.clear()), undefined);
  assert_equals(await req(p.count()), 0);
  await txDone(tx);
}, 'put, add, get, getAll, getAllKeys, getAllRecords, count, delete and clear');

promise_test(async t => {
  const db = await withDb(t, d => {
    d.createObjectStore('auto', {autoIncrement: true});
    d.createObjectStore('autokp', {keyPath: 'id', autoIncrement: true});
    d.createObjectStore('arr', {keyPath: ['a', 'b']});
    d.createObjectStore('nested', {keyPath: 'x.y.z', autoIncrement: true});
  });
  const tx = db.transaction(['auto', 'autokp', 'arr', 'nested'], 'readwrite');
  const a = tx.objectStore('auto'), ak = tx.objectStore('autokp');
  // Chrome: 1, 2, then an explicit 10 moves the generator past it, a smaller key does not move it, strings do not count.
  const auto = [await req(a.put('a')), await req(a.add('b')), await req(a.put('c', 10)), await req(a.put('d')), await req(a.put('e', 3)),
                await req(a.put('f', 'str')), await req(a.put('g')), await req(a.put('h', 11.5)), await req(a.put('i'))];
  assert_equals(JSON.stringify(auto), JSON.stringify([1, 2, 10, 11, 3, 'str', 12, 11.5, 13]));
  assert_equals(JSON.stringify([await req(ak.put({name: 'n1'})), await req(ak.put({name: 'n2', id: 20})), await req(ak.put({name: 'n3'}))]), '[1,20,21]');
  assert_equals(JSON.stringify(await req(ak.getAll())), '[{"name":"n1","id":1},{"name":"n2","id":20},{"name":"n3","id":21}]');
  assert_equals(JSON.stringify(await req(tx.objectStore('arr').put({a: 1, b: [2], c: 3}))), '[1,[2]]');
  const n = tx.objectStore('nested');
  assert_equals(await req(n.put({x: {y: {}}})), 1);
  assert_equals(await req(n.put({q: 1})), 2);  // the missing path members are created
  assert_equals(JSON.stringify(await req(n.getAll())), '[{"x":{"y":{"z":1}}},{"q":1,"x":{"y":{"z":2}}}]');
  assert_equals(msg(() => n.put({x: 5})).split(':')[0], 'DataError');  // a primitive in the path cannot take the key
  await txDone(tx);
}, 'key generators and in-line keys');

promise_test(async t => {
  const db = await withDb(t, d => { d.createObjectStore('s'); });
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const v = {d: new Date(5), r: /x/gi, m: new Map([[1, {a: 2}]]), st: new Set([1]), ab: new Uint8Array([1, 2, 3]), n: null, u: undefined, bi: 10n, nested: {a: [1, 2, {b: 3}]}, err: new RangeError('r'), s: 'str', neg0: -0};
  v.self = v;
  await req(s.put(v, 'sv'));
  const g = await req(s.get('sv'));
  assert_true(g !== v);
  assert_true(g.self === g);
  assert_equals(g.d.getTime(), 5);
  assert_equals(String(g.r), '/x/gi');
  assert_equals(g.m.get(1).a, 2);
  assert_true(g.st.has(1));
  assert_array_equals(Array.from(g.ab), [1, 2, 3]);
  assert_equals(g.n, null);
  assert_true('u' in g);
  assert_equals(typeof g.bi, 'bigint');
  assert_equals(JSON.stringify(g.nested), '{"a":[1,2,{"b":3}]}');
  assert_true(g.err instanceof RangeError);
  assert_equals(g.err.message, 'r');
  assert_true(Object.is(g.neg0, -0));
  await req(s.put({f: new Blob(['abc'], {type: 'text/x'})}, 'blob'));
  const b = (await req(s.get('blob'))).f;
  assert_true(b instanceof Blob);
  assert_equals(b.size, 3);
  assert_equals(b.type, 'text/x');
  assert_equals(await b.text(), 'abc');
  // The stored value is a snapshot: later changes to the original do not reach the database.
  const live = {n: 1};
  const putRequest = s.put(live, 'live');
  live.n = 2;
  await req(putRequest);
  assert_equals((await req(s.get('live'))).n, 1);
  // Reading twice gives separate copies, and a request's result is one object.
  const q = s.get('live');
  await req(q);
  assert_true(q.result === q.result);
  assert_true((await req(s.get('live'))) !== q.result);
  assert_throws_dom('DataCloneError', () => s.put(Symbol('x'), 'sym'));
  assert_throws_dom('DataCloneError', () => s.put({f() {}}, 'fn'));
  assert_throws_dom('DataCloneError', () => s.put(new Proxy({}, {}), 'proxy'));
  await txDone(tx);
}, 'values are structured-cloned in and out');

test(() => {
  const r = IDBKeyRange.bound(1, 5, true, false);
  assert_equals(Object.prototype.toString.call(r), '[object IDBKeyRange]');
  assert_equals(r.lower, 1);
  assert_equals(r.upper, 5);
  assert_equals(r.lowerOpen, true);
  assert_equals(r.upperOpen, false);
  assert_false(r.includes(1));
  assert_true(r.includes(5));
  assert_true(r.includes(3));
  assert_false(r.includes(6));
  assert_false(r.includes('x'));
  const upper = IDBKeyRange.upperBound('z', true);
  assert_equals(upper.lower, undefined);
  assert_equals(upper.upper, 'z');
  assert_equals(upper.lowerOpen, true);
  assert_equals(upper.upperOpen, true);
  const lower = IDBKeyRange.lowerBound(new Date(2));
  assert_equals(lower.lower.getTime(), 2);
  assert_equals(lower.upper, undefined);
  assert_equals(lower.lowerOpen, false);
  const only = IDBKeyRange.only([1, 2]);
  assert_equals(JSON.stringify(only.lower), '[1,2]');
  assert_false(only.lower === only.upper);
  assert_true(only.includes([1, 2]));
  const b1 = IDBKeyRange.bound(1, 1);
  assert_true(b1.includes(1));
  assert_equals(msg(() => IDBKeyRange.bound(5, 1)), "DataError: Failed to execute 'bound' on 'IDBKeyRange': The lower key is greater than the upper key.");
  assert_equals(msg(() => IDBKeyRange.bound(1, 1, true, false)), "DataError: Failed to execute 'bound' on 'IDBKeyRange': The lower key and upper key are equal and one of the bounds is open.");
  assert_equals(msg(() => IDBKeyRange.only({})), "DataError: Failed to execute 'only' on 'IDBKeyRange': The parameter is not a valid key.");
  assert_throws_dom('DataError', () => IDBKeyRange.only(undefined));
  assert_throws_dom('DataError', () => IDBKeyRange.lowerBound(NaN));
  assert_throws_dom('DataError', () => IDBKeyRange.upperBound(null));
  assert_throws_dom('DataError', () => r.includes({}));
  assert_throws_js(TypeError, () => new IDBKeyRange());
  assert_throws_js(TypeError, () => IDBKeyRange.only());
}, 'IDBKeyRange');

promise_test(async t => {
  // The order of keys across types in a store (§2.8), through getAllKeys.
  const db = await withDb(t, d => { d.createObjectStore('s'); });
  const tx = db.transaction('s', 'readwrite');
  const s = tx.objectStore('s');
  const keys = [[], [1], [1, 'a'], 'b', 'a', '', new Uint8Array([2]), new Uint8Array([1, 0]), new Date(100), new Date(-100), 100, -100, 0.5, Infinity, -Infinity, [[]], [[1]], [0, [1]]];
  for (const k of keys) s.put(0, k);
  const sorted = await req(s.getAllKeys());
  const describe = k => k instanceof ArrayBuffer ? 'bin' + Array.from(new Uint8Array(k)).join('.') : k instanceof Date ? 'date' + k.getTime() : typeof k === 'number' ? String(k) : JSON.stringify(k);
  assert_equals(sorted.map(describe).join(' '), '-Infinity -100 0.5 100 Infinity date-100 date100 "" "a" "b" bin1.0 bin2 [] [0,[1]] [1] [1,"a"] [[]] [[1]]');
  for (let i = 1; i < sorted.length; i++) assert_equals(indexedDB.cmp(sorted[i - 1], sorted[i]), -1, 'key ' + i);
  assert_equals(sorted.length, keys.length);
  await txDone(tx);
}, 'keys of all types sort by the specification order');

promise_test(async t => {
  const db = await withDb(t, d => {
    d.createObjectStore('s', {keyPath: 'k'});
    d.createObjectStore('o');
  });
  const tx = db.transaction(['s', 'o'], 'readwrite');
  const s = tx.objectStore('s');
  const log = [];
  // Keys are read from own properties of the clone, with the String length special case, Blob attributes included.
  for (const [label, value] of [['inherited', Object.create({k: 1})], ['getter', {get k() { return 7; }}], ['nan', {k: NaN}], ['date', {k: new Date(NaN)}], ['bool', {k: true}], ['array', {k: [1, [2]]}], ['sparse', {k: [1, , 3]}]]) {
    try { log.push(label + ':' + await req(s.put(value))); } catch (e) { log.push(label + ':' + (e && e.name)); }
  }
  assert_equals(log.join(), 'inherited:DataError,getter:7,nan:DataError,date:DataError,bool:DataError,array:1,2,sparse:DataError');
  const lengthStore = tx.objectStore('o');
  assert_equals(await req(lengthStore.put('value', 'k')), 'k');
  await txDone(tx);
}, 'key extraction rules for in-line keys');
