// IndexedDB 3 §5: indexedDB.open / deleteDatabase / databases / cmp, the upgrade transaction, version change events and
// connection closing. Event orders, readyStates and messages are Chrome 157's (tests/probes/webapi-storage-idb/indexeddb.js).
let counter = 0;
const nameOf = () => 'open-db-' + (++counter);
const wait = ms => new Promise(r => setTimeout(r, ms));
function openDb(name, version, upgrade) {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(name, version);
    if (upgrade) request.onupgradeneeded = e => upgrade(request.result, e, request);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
}
function deleteDb(name) {
  return new Promise(resolve => {
    const request = indexedDB.deleteDatabase(name);
    request.onsuccess = request.onerror = request.onblocked = () => resolve();
  });
}

test(() => {
  assert_equals(Object.prototype.toString.call(indexedDB), '[object IDBFactory]');
  assert_equals(indexedDB, indexedDB, 'a SameObject attribute');
  assert_equals(window.indexedDB, indexedDB);
  assert_array_equals(Object.getOwnPropertyNames(IDBFactory.prototype).sort(), ['cmp', 'constructor', 'databases', 'deleteDatabase', 'open']);
  for (const name of ['IDBRequest', 'IDBOpenDBRequest', 'IDBDatabase', 'IDBTransaction', 'IDBObjectStore', 'IDBIndex', 'IDBCursor', 'IDBFactory'])
    assert_throws_js(TypeError, () => new window[name](), name);
  assert_equals(Object.getPrototypeOf(IDBOpenDBRequest.prototype), IDBRequest.prototype);
  assert_equals(Object.getPrototypeOf(IDBCursorWithValue.prototype), IDBCursor.prototype);
  assert_equals(Object.getPrototypeOf(IDBDatabase.prototype), EventTarget.prototype);
  assert_equals(Object.getPrototypeOf(IDBVersionChangeEvent.prototype), Event.prototype);
}, 'the interfaces');

test(() => {
  const e = new IDBVersionChangeEvent('x', {oldVersion: 3, newVersion: null});
  assert_equals(e.oldVersion, 3);
  assert_equals(e.newVersion, null);
  assert_equals(e.type, 'x');
  const d = new IDBVersionChangeEvent('y');
  assert_equals(d.oldVersion, 0);
  assert_equals(d.newVersion, null);
  assert_equals(new IDBVersionChangeEvent('z', {newVersion: 9}).newVersion, 9);
  assert_throws_js(TypeError, () => new IDBVersionChangeEvent());
}, 'IDBVersionChangeEvent');

test(() => {
  assert_throws_js(TypeError, () => indexedDB.open('x', 0));
  assert_throws_js(TypeError, () => indexedDB.open('x', -1));
  assert_throws_js(TypeError, () => indexedDB.open('x', NaN));
  assert_throws_js(TypeError, () => indexedDB.open('x', 2 ** 53));
  assert_throws_js(TypeError, () => indexedDB.open());
  assert_throws_js(TypeError, () => indexedDB.deleteDatabase());
  try { indexedDB.open('x', 0); } catch (e) { assert_equals(e.message, "Failed to execute 'open' on 'IDBFactory': The version provided must not be 0."); }
}, 'open() argument errors');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  const log = [];
  await new Promise(resolve => {
    const request = indexedDB.open(name, 3);
    assert_equals(request.readyState, 'pending');
    assert_equals(Object.prototype.toString.call(request), '[object IDBOpenDBRequest]');
    assert_throws_dom('InvalidStateError', () => request.result);
    assert_throws_dom('InvalidStateError', () => request.error);
    request.onupgradeneeded = e => {
      const db = request.result;
      log.push(['upgradeneeded', e.oldVersion, e.newVersion, request.readyState, db.version, request.transaction.mode, e.constructor.name, e.bubbles, e.cancelable, db.objectStoreNames.length]);
      db.createObjectStore('s');
      request.transaction.oncomplete = () => log.push('tx.complete');
      request.transaction.onabort = () => log.push('tx.abort');
    };
    request.onsuccess = () => {
      log.push(['success', request.readyState, request.result.version, request.transaction, request.error]);
      request.result.close();
      resolve();
    };
    request.onerror = () => { log.push('error'); resolve(); };
  });
  assert_equals(JSON.stringify(log), JSON.stringify([['upgradeneeded', 0, 3, 'done', 3, 'versionchange', 'IDBVersionChangeEvent', false, false, 0], 'tx.complete', ['success', 'done', 3, null, null]]));
}, 'open() on a new database: upgradeneeded, the upgrade transaction completes, then success');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  (await openDb(name, 3)).close();
  const result = await new Promise(resolve => {
    const request = indexedDB.open(name, 2);
    request.onerror = e => resolve([request.error.name, request.error.message, e.bubbles, e.cancelable, request.readyState]);
    request.onsuccess = () => resolve('success');
  });
  assert_equals(JSON.stringify(result), JSON.stringify(['VersionError', 'The requested version (2) is less than the existing version (3).', true, true, 'done']));
  const db = await openDb(name);  // no version: the existing one, no upgrade
  assert_equals(db.version, 3);
  db.close();
  const fresh = await openDb(nameOf());  // a new database defaults to version 1
  assert_equals(fresh.version, 1);
  fresh.close();
}, 'VersionError for a lower version; the default version');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  const db = await openDb(name, 1, d => { d.createObjectStore('b'); d.createObjectStore('a', {keyPath: 'id'}); });
  assert_equals(db.name, name);
  assert_equals(Object.prototype.toString.call(db), '[object IDBDatabase]');
  assert_array_equals([...db.objectStoreNames], ['a', 'b']);
  assert_true(db.objectStoreNames instanceof DOMStringList);
  assert_equals(Object.prototype.toString.call(db.objectStoreNames), '[object DOMStringList]');
  assert_equals(db.objectStoreNames.length, 2);
  assert_equals(db.objectStoreNames.item(0), 'a');
  assert_equals(db.objectStoreNames.item(5), null);
  assert_equals(db.objectStoreNames[1], 'b');
  assert_true(db.objectStoreNames.contains('b'));
  assert_false(db.objectStoreNames.contains('c'));
  db.close();
}, 'IDBDatabase attributes and objectStoreNames');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  const db = await openDb(name, 1, d => { d.createObjectStore('s'); });
  assert_throws_dom('InvalidStateError', () => db.createObjectStore('z'));
  assert_throws_dom('InvalidStateError', () => db.deleteObjectStore('s'));
  assert_throws_js(TypeError, () => db.transaction('s', 'versionchange'));
  db.close();
  assert_throws_dom('InvalidStateError', () => db.transaction('s'));
  try { db.transaction('s'); } catch (e) { assert_equals(e.message, "Failed to execute 'transaction' on 'IDBDatabase': The database connection is closing."); }
  db.close();  // closing twice is harmless
}, 'operations outside the upgrade transaction and after close()');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  const log = [];
  const first = await openDb(name, 1, d => d.createObjectStore('s'));
  first.onversionchange = e => log.push(['versionchange', e.oldVersion, e.newVersion, e.constructor.name, e.target === first, e.bubbles, e.cancelable]);
  await new Promise(resolve => {
    const request = indexedDB.open(name, 2);
    request.onblocked = e => { log.push(['blocked', e.oldVersion, e.newVersion, e.constructor.name, request.readyState]); setTimeout(() => first.close(), 5); };
    request.onupgradeneeded = e => log.push(['upgradeneeded', e.oldVersion, e.newVersion]);
    request.onsuccess = () => { log.push('success'); request.result.close(); resolve(); };
    request.onerror = () => resolve();
  });
  assert_equals(JSON.stringify(log), JSON.stringify([['versionchange', 1, 2, 'IDBVersionChangeEvent', true, false, false], ['blocked', 1, 2, 'IDBVersionChangeEvent', 'pending'], ['upgradeneeded', 1, 2], 'success']));
}, 'versionchange then blocked at the open request while another connection stays open');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  const first = await openDb(name, 1);
  first.onversionchange = () => first.close();  // the polite page closes in versionchange: no blocked event
  const log = [];
  await new Promise(resolve => {
    const request = indexedDB.open(name, 2);
    request.onblocked = () => log.push('blocked');
    request.onupgradeneeded = () => log.push('upgradeneeded');
    request.onsuccess = () => { log.push('success'); request.result.close(); resolve(); };
  });
  assert_equals(log.join(), 'upgradeneeded,success');
}, 'no blocked event when the other connection closes in versionchange');

promise_test(async t => {
  const name = nameOf();
  const db = await openDb(name, 2, d => d.createObjectStore('s'));
  const log = [];
  db.onversionchange = e => { log.push(['versionchange', e.oldVersion, e.newVersion]); db.close(); };
  await new Promise(resolve => {
    const request = indexedDB.deleteDatabase(name);
    assert_equals(Object.prototype.toString.call(request), '[object IDBOpenDBRequest]');
    request.onsuccess = e => { log.push(['success', request.result, e.constructor.name, e.oldVersion, e.newVersion, request.readyState]); resolve(); };
    request.onerror = () => { log.push('error'); resolve(); };
    request.onblocked = () => log.push('blocked');
  });
  assert_equals(JSON.stringify(log), JSON.stringify([['versionchange', 2, null], ['success', null, 'IDBVersionChangeEvent', 2, null, 'done']]));
  assert_throws_dom('InvalidStateError', () => db.transaction('s'));
  const reopened = await new Promise(resolve => {
    const request = indexedDB.open(name);
    request.onupgradeneeded = e => resolve(['upgrade', e.oldVersion]);
    request.onsuccess = () => request.result.close();
  });
  assert_equals(JSON.stringify(reopened), JSON.stringify(['upgrade', 0]), 'the deleted database is gone');
  await deleteDb(name);
}, 'deleteDatabase: versionchange with a null version, success with the old version');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  const db = await openDb(name, 1);
  const log = [];
  await new Promise(resolve => {
    const request = indexedDB.deleteDatabase(name);
    request.onblocked = e => { log.push(['blocked', e.oldVersion, e.newVersion]); db.close(); };
    request.onsuccess = () => { log.push('success'); resolve(); };
  });
  assert_equals(JSON.stringify(log), JSON.stringify([['blocked', 1, null], 'success']));
}, 'deleteDatabase is blocked while a connection stays open');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  (await openDb(name, 1, d => d.createObjectStore('s'))).close();
  const log = await new Promise(resolve => {
    const events = [];
    const request = indexedDB.open(name, 5);
    request.onupgradeneeded = () => {
      request.result.createObjectStore('t');
      events.push(['upgrade', request.result.version, [...request.result.objectStoreNames].join()]);
      request.transaction.abort();
      events.push(['aborted', request.result.version, request.readyState]);
    };
    request.onerror = e => {
      events.push(['error', request.error.name, request.error.message, request.result === undefined ? 'undefined' : String(request.result), request.readyState, e.bubbles, e.cancelable]);
      const again = indexedDB.open(name);
      again.onsuccess = () => { events.push(['version', again.result.version, [...again.result.objectStoreNames].join()]); again.result.close(); resolve(events); };
    };
    request.onsuccess = () => resolve(['success?!']);
  });
  assert_equals(JSON.stringify(log), JSON.stringify([
    ['upgrade', 5, 's,t'], ['aborted', 1, 'done'],
    ['error', 'AbortError', 'Version change transaction was aborted in upgradeneeded event handler.', 'undefined', 'done', true, true],
    ['version', 1, 's']]));
}, 'aborting the upgrade transaction restores the version and the stores');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  const log = await new Promise(resolve => {
    const events = [];
    const request = indexedDB.open(name, 1);
    request.onupgradeneeded = () => { request.result.createObjectStore('s'); request.result.close(); events.push('closed'); };
    request.onerror = () => { events.push(['error', request.error.name, request.error.message]); resolve(events); };
    request.onsuccess = () => { events.push('success'); resolve(events); };
  });
  assert_equals(JSON.stringify(log), JSON.stringify(['closed', ['error', 'AbortError', 'The connection was closed.']]));
}, 'closing the connection inside upgradeneeded fails the open with AbortError');

promise_test(async t => {
  const a = nameOf(), b = nameOf();
  t.add_cleanup(() => Promise.all([deleteDb(a), deleteDb(b)]));
  (await openDb(b, 4)).close();
  (await openDb(a, 2)).close();
  const list = await indexedDB.databases();
  assert_true(Array.isArray(list));
  const mine = list.filter(d => d.name === a || d.name === b).sort((x, y) => x.name < y.name ? -1 : 1);
  assert_equals(JSON.stringify(mine), JSON.stringify([{name: a, version: 2}, {name: b, version: 4}].sort((x, y) => x.name < y.name ? -1 : 1)));
  assert_equals(Object.keys(mine[0]).join(), 'name,version');
}, 'databases() lists the existing databases');

test(() => {
  assert_equals(indexedDB.cmp(1, 2), -1);
  assert_equals(indexedDB.cmp(2, 1), 1);
  assert_equals(indexedDB.cmp('a', 'a'), 0);
  assert_equals(indexedDB.cmp([1, 2], [1, 3]), -1);
  assert_equals(indexedDB.cmp(new Date(5), 4), 1);
  assert_equals(indexedDB.cmp('a', new Date(1)), 1);
  assert_equals(indexedDB.cmp(new ArrayBuffer(2), 'zz'), 1);
  assert_equals(indexedDB.cmp([], new ArrayBuffer(1)), 1);
  assert_equals(indexedDB.cmp(-0, 0), 0);
  assert_equals(indexedDB.cmp(Infinity, 1), 1);
  assert_equals(indexedDB.cmp(new Uint8Array([1, 2]), new Uint8Array([1, 3]).buffer), -1);
  assert_equals(indexedDB.cmp(new DataView(new ArrayBuffer(2)), new Uint8Array(2)), 0);
  assert_equals(indexedDB.cmp([[1], 'a'], [[1], 'b']), -1);
  for (const bad of [{}, NaN, undefined, null, true, Symbol(), () => {}, new Date(NaN), [1, , 3], 10n])
    assert_throws_dom('DataError', () => indexedDB.cmp(bad, 1), String(typeof bad));
  const cycle = []; cycle[0] = cycle;
  assert_throws_dom('DataError', () => indexedDB.cmp(cycle, 1));
  try { indexedDB.cmp({}, 1); } catch (e) { assert_equals(e.message, "Failed to execute 'cmp' on 'IDBFactory': The parameter is not a valid key."); }
  assert_throws_js(TypeError, () => indexedDB.cmp(1));
}, 'cmp()');

promise_test(async t => {
  const name = nameOf();
  t.add_cleanup(() => deleteDb(name));
  // Two opens queue in order; the second sees the first's upgrade.
  const log = [];
  const r1 = indexedDB.open(name, 1);
  r1.onupgradeneeded = () => { r1.result.createObjectStore('one'); log.push('r1.upgrade'); };
  r1.onsuccess = () => { log.push('r1.success'); r1.result.close(); };
  const r2 = indexedDB.open(name, 2);
  r2.onupgradeneeded = e => { log.push(['r2.upgrade', e.oldVersion, [...r2.result.objectStoreNames].join()]); r2.result.createObjectStore('two'); };
  const done = new Promise(resolve => { r2.onsuccess = () => { log.push('r2.success'); r2.result.close(); resolve(); }; });
  await done;
  assert_equals(JSON.stringify(log), JSON.stringify(['r1.upgrade', 'r1.success', ['r2.upgrade', 1, 'one'], 'r2.success']));
}, 'open requests of one database run in order');
