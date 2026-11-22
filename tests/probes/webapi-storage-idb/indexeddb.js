// webapi-storage-idb: IndexedDB shapes, error names and messages, and event orders in Chrome.
const out = {};
const log = [];
const t = (name, f) => { try { out[name] = f(); } catch (e) { out[name] = 'throws ' + e.name + ': ' + e.message; } };
const ta = async (name, f) => { try { out[name] = await f(); } catch (e) { out[name] = 'throws ' + (e && e.name) + ': ' + (e && e.message); } };
const del = n => new Promise(r => { const q = indexedDB.deleteDatabase(n); q.onsuccess = q.onerror = q.onblocked = () => r(); });
const open = (n, v, up) => new Promise((res, rej) => { const q = indexedDB.open(n, v); q.onupgradeneeded = e => up && up(q.result, e, q); q.onsuccess = () => res(q.result); q.onerror = () => rej(q.error); q.onblocked = () => log.push('blocked'); });
const done = tx => new Promise((res, rej) => { tx.oncomplete = () => res('complete'); tx.onabort = () => rej(tx.error || new Error('aborted')); });
const req = r => new Promise((res, rej) => { r.onsuccess = () => res(r.result); r.onerror = () => rej(r.error); });

await del('p1');
out.factory = [Object.prototype.toString.call(indexedDB), typeof IDBFactory, Object.getOwnPropertyNames(IDBFactory.prototype).sort().join(',')];
t('shapes', () => ['IDBRequest', 'IDBOpenDBRequest', 'IDBDatabase', 'IDBTransaction', 'IDBObjectStore', 'IDBIndex', 'IDBCursor', 'IDBCursorWithValue', 'IDBKeyRange', 'IDBVersionChangeEvent', 'IDBRecord'].map(n => n + ':' + (typeof window[n] === 'undefined' ? 'missing' : Object.getOwnPropertyNames(window[n].prototype).sort().join('|'))));
t('open0', () => indexedDB.open('p1', 0));
t('openNeg', () => indexedDB.open('p1', -1));
t('openNaN', () => indexedDB.open('p1', NaN));
t('openBig', () => indexedDB.open('p1', 2 ** 53));
t('openStr', () => { const r = indexedDB.open('p1', '3'); r.onsuccess = () => r.result.close(); return typeof r; });
t('cmp', () => [indexedDB.cmp(1, 2), indexedDB.cmp('a', 'a'), indexedDB.cmp([1, 2], [1, 3]), indexedDB.cmp(new Date(5), 4), indexedDB.cmp('a', new Date(1)), indexedDB.cmp(new ArrayBuffer(2), 'zz'), indexedDB.cmp([], new ArrayBuffer(1)), indexedDB.cmp(-0, 0)]);
t('cmpBad', () => indexedDB.cmp({}, 1));
t('cmpNaN', () => indexedDB.cmp(NaN, 1));
t('cmpUndef', () => indexedDB.cmp(undefined, 1));
t('cmpBool', () => indexedDB.cmp(true, 1));
t('cmpInf', () => indexedDB.cmp(Infinity, 1));
t('cmpTyped', () => indexedDB.cmp(new Uint8Array([1, 2]), new Uint8Array([1, 3]).buffer));
t('cmpCycle', () => { const a = []; a[0] = a; return indexedDB.cmp(a, 1); });
t('cmpSparse', () => indexedDB.cmp([1, , 3], 1));
t('keyRange', () => { const r = IDBKeyRange.bound(1, 5, true, false); return [r.lower, r.upper, r.lowerOpen, r.upperOpen, r.includes(1), r.includes(5), r.includes(3), r.includes(6)]; });
t('keyRangeBad', () => IDBKeyRange.bound(5, 1));
t('keyRangeBad2', () => IDBKeyRange.bound(1, 1, true, false));
t('keyRangeBad3', () => IDBKeyRange.only({}));
t('keyRangeBad4', () => IDBKeyRange.only(undefined));
t('keyRangeBad5', () => new IDBKeyRange());
t('keyRangeBound1', () => { const r = IDBKeyRange.bound(1, 1); return [r.lower, r.upper, r.lowerOpen, r.upperOpen]; });
t('keyRangeInc', () => IDBKeyRange.lowerBound(3).includes({}));
t('keyRangeUpper', () => { const r = IDBKeyRange.upperBound('z', true); return [r.lower === undefined, r.upper, r.lowerOpen, r.upperOpen]; });
t('keyRangeSame', () => { const r = IDBKeyRange.only([1, 2]); return [r.lower === r.lower, r.lower === r.upper, JSON.stringify(r.lower)]; });

// --- open / upgrade event order ---
await del('p1');
const evlog = [];
await new Promise(res => {
  const q = indexedDB.open('p1', 3);
  q.onupgradeneeded = e => { evlog.push(['upgradeneeded', e.oldVersion, e.newVersion, q.readyState, q.result.version, q.transaction && q.transaction.mode, e.constructor.name, e.bubbles, e.cancelable, q.result.objectStoreNames.length]);
    const db = q.result; db.createObjectStore('s'); q.transaction.oncomplete = () => evlog.push('tx.complete'); q.transaction.onabort = () => evlog.push('tx.abort'); };
  q.onsuccess = () => { evlog.push(['success', q.readyState, q.result.version, q.transaction, q.error]); q.result.close(); res(); };
  q.onerror = () => { evlog.push(['error', q.error && q.error.name]); res(); };
});
out.openOrder = evlog;
out.reopenVersionError = await new Promise(res => { const q = indexedDB.open('p1', 2); q.onerror = e => res([q.error.name, q.error.message, e.bubbles, e.cancelable, q.readyState]); q.onsuccess = () => res('success'); });
out.dbs = JSON.stringify(await indexedDB.databases());
t('pendingResult', () => { const q = indexedDB.open('p1'); q.onsuccess = () => q.result.close(); try { q.result; return ['result ok', q.readyState]; } catch (e) { return [e.name, e.message]; } });
t('pendingError', () => { const q = indexedDB.open('p1'); q.onsuccess = () => q.result.close(); try { return q.error; } catch (e) { return [e.name, e.message]; } });
await new Promise(r => setTimeout(r, 50));
// --- store errors ---
const db = await open('p2', 1, (d, e, q) => {
  d.createObjectStore('plain');
  d.createObjectStore('kp', {keyPath: 'id'});
  d.createObjectStore('auto', {autoIncrement: true});
  const ak = d.createObjectStore('autokp', {keyPath: 'id', autoIncrement: true});
  ak.createIndex('byName', 'name', {unique: true});
  d.createObjectStore('arr', {keyPath: ['a', 'b']});
  out.upgradeShape = [d.objectStoreNames instanceof DOMStringList, Object.prototype.toString.call(d.objectStoreNames), d.objectStoreNames.length, [...d.objectStoreNames].join(','), d.objectStoreNames.contains('kp'), d.objectStoreNames.item(1), d.objectStoreNames[2]];
  try { d.createObjectStore('plain'); } catch (x) { out.dupStore = [x.name, x.message]; }
  try { d.createObjectStore('bad', {keyPath: 'a b'}); } catch (x) { out.badKeyPath = [x.name, x.message]; }
  try { d.createObjectStore('bad2', {keyPath: '', autoIncrement: true}); out.emptyKpAuto = 'ok'; } catch (x) { out.emptyKpAuto = [x.name, x.message]; }
  try { d.createObjectStore('bad3', {keyPath: ['a', 'b'], autoIncrement: true}); } catch (x) { out.arrKpAuto = [x.name, x.message]; }
  try { d.createObjectStore('bad4', {keyPath: 'a..b'}); } catch (x) { out.badKeyPath2 = [x.name, x.message]; }
  try { d.createObjectStore('bad5', {keyPath: []}); } catch (x) { out.emptyArrKp = [x.name, x.message]; }
  try { d.deleteObjectStore('nope'); } catch (x) { out.delMissing = [x.name, x.message]; }
  const s = d.transaction === undefined ? null : q.transaction.objectStore('kp');
  out.storeShape = [s.name, JSON.stringify(s.keyPath), s.autoIncrement, s.indexNames.length, s.transaction === q.transaction, Object.prototype.toString.call(s)];
  s.createIndex('i1', 'x'); s.createIndex('i2', ['x', 'y'], {multiEntry: false});
  try { s.createIndex('i1', 'x'); } catch (x) { out.dupIndex = [x.name, x.message]; }
  try { s.createIndex('i3', ['x', 'y'], {multiEntry: true}); } catch (x) { out.arrMultiEntry = [x.name, x.message]; }
  try { s.createIndex('i4', 'x y'); } catch (x) { out.badIndexKp = [x.name, x.message]; }
  try { s.deleteIndex('zz'); } catch (x) { out.delIndexMissing = [x.name, x.message]; }
  try { s.index('zz'); } catch (x) { out.indexMissing = [x.name, x.message]; }
  const ix = s.index('i1'); out.indexShape = [ix.name, ix.keyPath, ix.unique, ix.multiEntry, ix.objectStore === s, s.index('i1') === ix, Object.prototype.toString.call(ix), JSON.stringify(s.index('i2').keyPath), s.indexNames[0]];
  s.name = 'kp2'; out.renamed = [s.name, d.objectStoreNames.contains('kp'), d.objectStoreNames.contains('kp2')]; s.name = 'kp';
  try { s.name = 'plain'; } catch (x) { out.renameDup = [x.name, x.message]; }
  try { ix.name = 'i2'; } catch (x) { out.renameIdxDup = [x.name, x.message]; }
});
out.dbShape = [db.name, db.version, [...db.objectStoreNames].join(','), Object.prototype.toString.call(db)];
t('txErrors', () => {
  const r = {};
  try { db.transaction([]); } catch (x) { r.empty = [x.name, x.message]; }
  try { db.transaction('nope'); } catch (x) { r.missing = [x.name, x.message]; }
  try { db.transaction('plain', 'versionchange'); } catch (x) { r.vc = [x.name, x.message]; }
  try { db.transaction('plain', 'bogus'); } catch (x) { r.bogus = [x.name, x.message]; }
  try { db.transaction('plain', 'readonly', {durability: 'bad'}); } catch (x) { r.dur = [x.name, x.message]; }
  try { db.createObjectStore('z'); } catch (x) { r.createOutside = [x.name, x.message]; }
  try { db.deleteObjectStore('plain'); } catch (x) { r.deleteOutside = [x.name, x.message]; }
  const tx = db.transaction(['plain', 'kp'], 'readwrite', {durability: 'relaxed'});
  r.txShape = [tx.mode, tx.durability, tx.db === db, [...tx.objectStoreNames].join(','), tx.error, Object.prototype.toString.call(tx), tx.objectStore('plain') === tx.objectStore('plain')];
  try { tx.objectStore('auto'); } catch (x) { r.outOfScope = [x.name, x.message]; }
  const st = tx.objectStore('plain');
  try { st.put(1, 'k', 'extra'); r.extraArg = 'ok'; } catch (x) { r.extraArg = [x.name, x.message]; }
  try { tx.objectStore('kp').put({id: 1}, 1); } catch (x) { r.inlineWithKey = [x.name, x.message]; }
  try { st.put(1); } catch (x) { r.noKey = [x.name, x.message]; }
  try { st.put(1, {}); } catch (x) { r.badKey = [x.name, x.message]; }
  try { st.put(() => {}, 1); } catch (x) { r.clone = [x.name, x.message, x.code]; }
  try { tx.objectStore('kp').put({}); } catch (x) { r.noInlineKey = [x.name, x.message]; }
  try { tx.objectStore('kp').put({id: {}}); } catch (x) { r.badInlineKey = [x.name, x.message]; }
  try { st.get(); } catch (x) { r.getNoArg = [x.name, x.message]; }
  try { st.get({}); } catch (x) { r.getBad = [x.name, x.message]; }
  try { st.delete(undefined); } catch (x) { r.delUndef = [x.name, x.message]; }
  try { st.count(null); r.countNull = 'ok'; } catch (x) { r.countNull = [x.name, x.message]; }
  try { st.getAll(null, 0); r.getAllZero = 'ok'; } catch (x) { r.getAllZero = [x.name, x.message]; }
  try { st.getAll(null, -1); } catch (x) { r.getAllNeg = [x.name, x.message]; }
  try { st.openCursor({}); } catch (x) { r.cursorBad = [x.name, x.message]; }
  try { st.openCursor(null, 'sideways'); } catch (x) { r.cursorDir = [x.name, x.message]; }
  try { st.index('x'); } catch (x) { r.indexOnPlain = [x.name, x.message]; }
  try { st.createIndex('a', 'b'); } catch (x) { r.createIndexOutside = [x.name, x.message]; }
  try { st.deleteIndex('a'); } catch (x) { r.deleteIndexOutside = [x.name, x.message]; }
  try { st.name = 'x'; } catch (x) { r.renameOutside = [x.name, x.message]; }
  tx.abort();
  try { tx.abort(); } catch (x) { r.abortTwice = [x.name, x.message]; }
  try { tx.objectStore('plain'); } catch (x) { r.afterAbort = [x.name, x.message]; }
  try { st.put(1, 1); } catch (x) { r.putAfterAbort = [x.name, x.message]; }
  const ro = db.transaction('plain');
  try { ro.objectStore('plain').put(1, 1); } catch (x) { r.readonlyPut = [x.name, x.message]; }
  try { ro.objectStore('plain').clear(); } catch (x) { r.readonlyClear = [x.name, x.message]; }
  ro.abort();
  return r;
});
// --- inactive transaction ---
await ta('inactive', async () => { const tx = db.transaction('plain', 'readwrite'); await new Promise(r => setTimeout(r, 10)); const st = tx.objectStore('plain'); try { st.put(1, 1); } catch (x) { return [x.name, x.message]; } return 'no throw'; });
await ta('finished', async () => { const tx = db.transaction('plain', 'readwrite'); const st = tx.objectStore('plain'); await done(tx); try { st.put(1, 1); } catch (x) { return [x.name, x.message]; } return 'no throw'; });
// --- put / get / events ---
await ta('putget', async () => {
  const tx = db.transaction(['plain', 'kp', 'auto', 'autokp', 'arr'], 'readwrite');
  const r = {};
  const p = tx.objectStore('plain'), k = tx.objectStore('kp'), a = tx.objectStore('auto'), ak = tx.objectStore('autokp'), ar = tx.objectStore('arr');
  const q1 = p.put({a: 1}, 'x');
  r.reqShape = [q1.readyState, q1.source === p, q1.transaction === tx, Object.prototype.toString.call(q1)];
  try { q1.result; } catch (x) { r.pendingResult = [x.name, x.message]; }
  r.putKey = await req(q1);
  r.after = [q1.readyState, q1.error];
  r.addDup = await new Promise(res => { const q = p.add(1, 'x'); q.onerror = e => { res([q.error.name, q.error.message, e.type, e.bubbles, e.cancelable, e.target === q]); e.preventDefault(); }; q.onsuccess = () => res('succ'); });
  r.auto = [await req(a.put('a')), await req(a.add('b')), await req(a.put('c', 10)), await req(a.put('d')), await req(a.put('e', 3)), await req(a.put('f', 'str')), await req(a.put('g')), await req(a.put('h', 11.5)), await req(a.put('i'))];
  r.autokp = [await req(ak.put({name: 'n1'})), await req(ak.put({name: 'n2', id: 20})), await req(ak.put({name: 'n3'}))];
  r.autokpGet = JSON.stringify(await req(ak.getAll()));
  r.arrkp = await req(ar.put({a: 1, b: [2], c: 3}));
  r.kpDate = (await req(k.put({id: new Date(7)}))).getTime();
  r.keyTypes = [];
  for (const kk of [1.5, -0, 'a', new Date(0), [1, 'b'], new Uint8Array([1, 2]), new ArrayBuffer(1)]) r.keyTypes.push(Object.prototype.toString.call(await req(p.put(1, kk))));
  r.getMissing = await req(p.get('nope'));
  r.getRange = await req(p.get(IDBKeyRange.bound('a', 'b')));
  r.count = [await req(p.count()), await req(p.count('x')), await req(p.count(IDBKeyRange.lowerBound('a')))];
  r.getAllKeys = (await req(p.getAllKeys())).map(x => Object.prototype.toString.call(x) + ':' + String(x)).join(',');
  r.getKey = [await req(p.getKey('x')), await req(p.getKey('nope'))];
  r.getAllN = (await req(p.getAllKeys(null, 2))).length;
  r.getAllOpts = (await req(p.getAllKeys({query: IDBKeyRange.lowerBound('a'), count: 1, direction: 'prev'}))).map(String);
  r.getAllOptsDir = (await req(p.getAll({direction: 'prev'}))).length;
  const rec = p.getAllRecords ? await req(p.getAllRecords({count: 2})) : 'none';
  r.records = rec === 'none' ? rec : [rec.length, Object.prototype.toString.call(rec[0]), String(rec[0] && rec[0].key), String(rec[0] && rec[0].primaryKey)];
  r.delete = [await req(p.delete('x')), await req(p.delete('x')), await req(p.clear())];
  r.countAfter = await req(p.count());
  return r;
});
// --- transaction completion order ---
await ta('txOrder', async () => {
  const order = [];
  const tx = db.transaction('plain', 'readwrite');
  tx.oncomplete = () => order.push('complete'); tx.onabort = () => order.push('abort'); tx.onerror = () => order.push('tx.error');
  db.onabort = () => order.push('db.abort'); db.onerror = () => order.push('db.error');
  const p = tx.objectStore('plain');
  const r1 = p.put(1, 'a'); r1.onsuccess = e => order.push(['s1', e.target === r1, e.bubbles, e.cancelable, e.type, tx.mode]);
  const r2 = p.add(1, 'a'); r2.onerror = e => order.push(['e2', e.bubbles, e.cancelable]); r2.onsuccess = () => order.push('s2');
  const r3 = p.put(2, 'b'); r3.onsuccess = () => order.push('s3');
  await new Promise(r => tx.oncomplete = tx.onabort = () => { order.push('end'); r(); });
  await new Promise(r => setTimeout(r, 10));
  db.onabort = db.onerror = null;
  return [order, tx.error && tx.error.name, tx.error && tx.error.message];
});
await ta('txOrderPrevented', async () => {
  const order = [];
  const tx = db.transaction('plain', 'readwrite');
  tx.oncomplete = () => order.push('complete'); tx.onabort = () => order.push('abort');
  const p = tx.objectStore('plain');
  p.put(1, 'a');
  const r2 = p.add(1, 'a'); r2.onerror = e => { order.push('e2'); e.preventDefault(); };
  p.put(2, 'b').onsuccess = () => order.push('s3');
  await new Promise(r => tx.oncomplete = tx.onabort = () => { order.push('end'); r(); });
  return order;
});
await ta('abortOrder', async () => {
  const order = [];
  const tx = db.transaction('plain', 'readwrite');
  const p = tx.objectStore('plain');
  const q = p.put(1, 'zz'); q.onerror = e => order.push(['req.error', q.error.name, q.error.message, e.bubbles]); q.onsuccess = () => order.push('req.success');
  tx.onabort = e => order.push(['abort', e.bubbles, e.cancelable, tx.error]);
  db.onabort = e => order.push('db.abort');
  tx.abort();
  order.push('after abort()');
  await new Promise(r => setTimeout(r, 20));
  db.onabort = null;
  const rd = db.transaction('plain'); const g = await req(rd.objectStore('plain').get('zz'));
  return [order, g];
});
// --- cursors ---
await ta('cursors', async () => {
  const r = {};
  const tx = db.transaction(['kp'], 'readwrite');
  const s = tx.objectStore('kp');
  for (const i of [1, 2, 3, 4, 5]) s.put({id: i, x: i % 2 ? 'odd' : 'even', y: i});
  const cur = s.openCursor();
  r.cursorReq = [Object.prototype.toString.call(cur)];
  const seen = [];
  await new Promise(res => { cur.onsuccess = () => { const c = cur.result; if (!c) { res(); return; } seen.push([c.key, c.primaryKey, c.value.id, c.direction, c.source === s, c.request === cur, Object.prototype.toString.call(c)].join('/')); c.continue(); }; });
  r.seen = seen;
  r.cursorDone = [cur.result, cur.readyState];
  const keys = [];
  const kc = s.openKeyCursor(IDBKeyRange.bound(2, 4), 'prev');
  await new Promise(res => { kc.onsuccess = () => { const c = kc.result; if (!c) return res(); keys.push([c.key, Object.prototype.toString.call(c), 'value' in c]); c.continue(); }; });
  r.keyCursor = keys;
  const adv = s.openCursor(); const advs = [];
  await new Promise(res => { adv.onsuccess = () => { const c = adv.result; if (!c) return res(); advs.push(c.key); c.advance(2); }; });
  r.advance = advs;
  const cont = s.openCursor(); const conts = [];
  await new Promise(res => { cont.onsuccess = () => { const c = cont.result; if (!c) return res(); conts.push(c.key); c.continue(c.key === 1 ? 4 : undefined); }; });
  r.continueKey = conts;
  const bad = s.openCursor(); await new Promise(res => { bad.onsuccess = () => { const c = bad.result; try { c.continue(0); } catch (x) { r.contBack = [x.name, x.message]; } try { c.advance(0); } catch (x) { r.adv0 = [x.name, x.message]; } try { c.continue(); c.continue(); } catch (x) { r.contTwice = [x.name, x.message]; } try { c.update({id: 99}); } catch (x) { r.updateKeyChange = [x.name, x.message]; } res(); }; });
  const upd = s.openCursor(); await new Promise(res => { upd.onsuccess = () => { const c = upd.result; if (!c) return res(); if (c.key === 2) { c.update({id: 2, x: 'changed', y: 22}); c.delete(); } c.continue(); }; });
  await new Promise(r2 => setTimeout(r2, 5));
  return Object.assign(r, {after: JSON.stringify(await req(s.getAll()))});
});
await ta('indexCursors', async () => {
  const r = {};
  const tx = db.transaction(['kp'], 'readwrite');
  const s = tx.objectStore('kp');
  await req(s.clear());
  for (const [i, x] of [[1, 'a'], [2, 'b'], [3, 'a'], [4, 'c'], [5, 'b'], [6, 'a']]) s.put({id: i, x});
  const ix = s.index('i1');
  async function walk(dir, range) { const c = ix.openCursor(range, dir); const o = []; await new Promise(res => { c.onsuccess = () => { const cc = c.result; if (!cc) return res(); o.push(cc.key + ':' + cc.primaryKey); cc.continue(); }; }); return o.join(' '); }
  for (const d of ['next', 'nextunique', 'prev', 'prevunique']) r[d] = await walk(d);
  r.range = await walk('next', IDBKeyRange.bound('a', 'b', true, false));
  r.rangePrev = await walk('prev', IDBKeyRange.bound('a', 'b', false, true));
  const c = ix.openCursor(); const cp = []; await new Promise(res => { c.onsuccess = () => { const cc = c.result; if (!cc) return res(); cp.push(cc.key + ':' + cc.primaryKey); if (cc.key === 'a' && cc.primaryKey === 1) cc.continuePrimaryKey('b', 5); else cc.continue(); }; });
  r.continuePrimaryKey = cp.join(' ');
  r.indexGet = [JSON.stringify(await req(ix.get('a'))), await req(ix.getKey('a')), await req(ix.count('a')), (await req(ix.getAllKeys('a'))).join(','), (await req(ix.getAll('b'))).length, await req(ix.get('zz')), await req(ix.getKey('zz'))];
  r.indexDeleted = await new Promise(res => { try { ix.get('a'); res('ok'); } catch (x) { res([x.name, x.message]); } });
  return r;
});
// --- unique, multiEntry ---
await ta('uniqueMulti', async () => {
  const r = {};
  const d2 = await open('p3', 1, (d) => { const s = d.createObjectStore('s', {keyPath: 'id'}); s.createIndex('u', 'u', {unique: true}); s.createIndex('m', 'm', {multiEntry: true}); s.createIndex('mu', 'm', {multiEntry: true, unique: true}); s.createIndex('ar', ['p', 'q']); });
  const tx = d2.transaction('s', 'readwrite'); const s = tx.objectStore('s');
  s.put({id: 1, u: 'x', m: ['a', 'b', 'a'], p: 1, q: 2});
  r.uniq = await new Promise(res => { const q = s.put({id: 2, u: 'x', m: ['c']}); q.onerror = e => { res([q.error.name, q.error.message]); e.preventDefault(); }; q.onsuccess = () => res('ok'); });
  r.afterFail = await req(s.count());
  s.put({id: 3, m: 'z', p: 1}); s.put({id: 4, m: [['n']], p: 1, q: [1]}); s.put({id: 5, m: 5, p: new Date(2), q: 'k'});
  r.m = (await req(s.index('m').getAllKeys())).join(',');
  r.mDistinct = (await req(s.index('m').getAllKeys('a'))).join(',');
  r.mBad = await req(s.index('mu').count());
  r.ar = JSON.stringify(await req(s.index('ar').getAllKeys()));
  r.arCount = await req(s.index('ar').count());
  await done(tx);
  const tx2 = d2.transaction('s', 'readwrite'); const s2 = tx2.objectStore('s');
  const q = s2.put({id: 6, mu: 1, m: ['dup', 'dup']});
  await req(q); await req(s2.delete(1));
  r.afterDelete = (await req(s2.index('m').getAllKeys())).join(',');
  await done(tx2);
  d2.close();
  await del('p3');
  return r;
});
// --- createIndex on existing data with violation ---
await ta('createIndexViolation', async () => {
  await del('p4');
  const d0 = await open('p4', 1, d => { const s = d.createObjectStore('s'); s.put({v: 1}, 1); s.put({v: 1}, 2); });
  d0.close();
  return await new Promise(res => { const q = indexedDB.open('p4', 2); const ev = []; q.onupgradeneeded = () => { const tx = q.transaction; tx.onabort = () => ev.push(['tx.abort', tx.error && tx.error.name, tx.error && tx.error.message]); q.transaction.objectStore('s').createIndex('v', 'v', {unique: true}); ev.push('created'); };
    q.onerror = () => { ev.push(['open.error', q.error.name, q.error.message]); res(ev); }; q.onsuccess = () => { ev.push('success'); q.result.close(); res(ev); }; });
});
// --- versionchange / blocked ---
await ta('versionchange', async () => {
  await del('p5');
  const ev = [];
  const d1 = await open('p5', 1, d => d.createObjectStore('s'));
  d1.onversionchange = e => { ev.push(['vc', e.oldVersion, e.newVersion, e.constructor.name, e.target === d1, e.bubbles, e.cancelable]); };
  d1.onclose = () => ev.push('close-event');
  const r = await new Promise(res => { const q = indexedDB.open('p5', 2); q.onblocked = e => { ev.push(['blocked', e.oldVersion, e.newVersion, e.constructor.name, q.readyState]); setTimeout(() => d1.close(), 5); }; q.onupgradeneeded = e => ev.push(['up', e.oldVersion, e.newVersion]); q.onsuccess = () => { ev.push('ok'); q.result.close(); res(ev); }; q.onerror = () => res(['err', q.error.name]); });
  const delEv = [];
  const d2 = await open('p5', 2);
  d2.onversionchange = e => { delEv.push(['vc', e.oldVersion, e.newVersion]); d2.close(); };
  await new Promise(res => { const q = indexedDB.deleteDatabase('p5'); q.onsuccess = e => { delEv.push(['del-success', q.result, e.constructor.name, e.oldVersion, e.newVersion, q.readyState]); res(); }; q.onerror = () => { delEv.push('del-error'); res(); }; q.onblocked = () => delEv.push('del-blocked'); });
  let afterClose = 'x';
  try { d1.transaction('s'); } catch (x) { afterClose = [x.name, x.message]; }
  return [r, delEv, afterClose, JSON.stringify(await indexedDB.databases())];
});
await ta('upgradeAbort', async () => {
  await del('p6');
  const d1 = await open('p6', 1, d => d.createObjectStore('s'));
  d1.close();
  return await new Promise(res => { const ev = []; const q = indexedDB.open('p6', 5); q.onupgradeneeded = () => { q.transaction.objectStore ? 0 : 0; q.result.createObjectStore('t'); ev.push(['upgrade', q.result.version, [...q.result.objectStoreNames].join(',')]); q.transaction.abort(); ev.push(['aborted', q.result.version, q.readyState]); };
    q.onerror = e => { ev.push(['error', q.error && q.error.name, q.error && q.error.message, q.result === undefined ? 'undef' : String(q.result), q.readyState, e.bubbles, e.cancelable]); const q2 = indexedDB.open('p6'); q2.onsuccess = () => { ev.push(['version', q2.result.version, [...q2.result.objectStoreNames].join(',')]); q2.result.close(); res(ev); }; };
    q.onsuccess = () => res(['success?!']); });
});
await ta('closeInUpgrade', async () => {
  await del('p7');
  return await new Promise(res => { const q = indexedDB.open('p7', 1); const ev = []; q.onupgradeneeded = () => { q.result.createObjectStore('s'); q.result.close(); ev.push('closed'); }; q.onerror = () => { ev.push(['err', q.error.name, q.error.message]); res(ev); }; q.onsuccess = () => { ev.push('ok'); res(ev); }; });
});
await ta('structured', async () => {
  const tx = db.transaction('plain', 'readwrite'); const s = tx.objectStore('plain');
  const v = {d: new Date(5), r: /x/gi, m: new Map([[1, {a: 2}]]), st: new Set([1]), ab: new Uint8Array([1, 2, 3]), n: null, u: undefined, bi: 10n, nested: {a: [1, 2, {b: 3}]}, err: new RangeError('r')};
  v.self = v;
  await req(s.put(v, 'sv'));
  const g = await req(s.get('sv'));
  return [g !== v, g.self === g, g.d.getTime(), String(g.r), g.m.get(1).a, g.st.has(1), Array.from(g.ab).join(), g.n, 'u' in g, typeof g.bi, JSON.stringify(g.nested), g.err instanceof RangeError, g.err.message];
});
await ta('blobs', async () => { const tx = db.transaction('plain', 'readwrite'); const s = tx.objectStore('plain'); await req(s.put({f: new Blob(['abc'], {type: 'text/x'})}, 'blob')); const g = await req(s.get('blob')); return [g.f instanceof Blob, g.f.size, g.f.type, await g.f.text()]; });
await ta('requestSameResult', async () => { const tx = db.transaction('plain', 'readwrite'); const s = tx.objectStore('plain'); await req(s.put({a: 1}, 'same')); const q = s.get('same'); await req(q); return [q.result === q.result]; });
await ta('promiseInTx', async () => { const tx = db.transaction('plain', 'readwrite'); const s = tx.objectStore('plain'); await req(s.put(1, 'm1')); await Promise.resolve(); const v = await req(s.get('m1')); await done(tx); return [v]; });
await ta('timeoutInactive', async () => { const tx = db.transaction('plain', 'readwrite'); const s = tx.objectStore('plain'); return await new Promise(res => { s.put(1, 't').onsuccess = () => setTimeout(() => { try { s.put(2, 't2'); res('active'); } catch (x) { res([x.name, x.message]); } }, 0); }); });
db.close();
t('closedTx', () => db.transaction('plain'));
await del('p2'); await del('p1');
// workers do not matter here; the global shape does
t('global', () => [Object.getOwnPropertyDescriptor(window, 'indexedDB') && Object.keys(Object.getOwnPropertyDescriptor(window, 'indexedDB')).join(), indexedDB === indexedDB]);
t('versionChangeEvent', () => { const e = new IDBVersionChangeEvent('x', {oldVersion: 3, newVersion: null}); const e2 = new IDBVersionChangeEvent('y'); return [e.oldVersion, e.newVersion, e2.oldVersion, e2.newVersion, e.type]; });
t('ctors', () => ['IDBRequest', 'IDBTransaction', 'IDBDatabase', 'IDBObjectStore', 'IDBIndex', 'IDBCursor', 'IDBFactory', 'IDBOpenDBRequest'].map(n => { try { new window[n](); return n + ':ok'; } catch (e) { return n + ':' + e.message; } }));
return out;
