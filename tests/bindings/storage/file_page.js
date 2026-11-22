// WORKPLAN webapi-storage-idb acceptance: a test run on a file: page reads back localStorage and indexedDB data written by
// another file: page of the same Page (every file: document shares the storage key "file://", as in Chrome). The writer is
// pages/child.html in an iframe; file documents are cross-origin to each other, so it is driven with postMessage.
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
const req = r => new Promise((res, rej) => { r.onsuccess = () => res(r.result); r.onerror = () => rej(r.error); });

promise_test(async t => {
  localStorage.clear();
  sessionStorage.clear();
  indexedDB.deleteDatabase('file-page-db');
  const frame = await openChild();
  t.add_cleanup(() => { frame.remove(); localStorage.clear(); indexedDB.deleteDatabase('file-page-db'); });
  const wrote = await callChild(frame, `
    localStorage.setItem('from-child', 'hello from child.html');
    sessionStorage.setItem('from-child-session', 'session value');
    new Promise(resolve => {
      const request = indexedDB.open('file-page-db', 1);
      request.onupgradeneeded = () => {
        const store = request.result.createObjectStore('items', {keyPath: 'id'});
        store.put({id: 1, text: 'written by the child page'});
        store.put({id: 2, text: 'second'});
      };
      request.onsuccess = () => { request.result.close(); resolve('done'); };
      request.onerror = () => resolve('error: ' + request.error.name);
    })`);
  assert_equals(wrote, 'done');
  // localStorage written by the other file: page.
  assert_equals(localStorage.getItem('from-child'), 'hello from child.html');
  assert_equals(localStorage.length, 1);
  // sessionStorage is per top-level browsing context, which the frame shares with this page.
  assert_equals(sessionStorage.getItem('from-child-session'), 'session value');
  // indexedDB written by the other file: page.
  const db = await new Promise((resolve, reject) => {
    const request = indexedDB.open('file-page-db');
    request.onupgradeneeded = () => reject(new Error('the database should already exist'));
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error);
  });
  assert_equals(db.version, 1);
  assert_array_equals([...db.objectStoreNames], ['items']);
  const rows = await req(db.transaction('items').objectStore('items').getAll());
  assert_equals(JSON.stringify(rows), '[{"id":1,"text":"written by the child page"},{"id":2,"text":"second"}]');
  assert_true((await indexedDB.databases()).some(d => d.name === 'file-page-db' && d.version === 1));
  // The reverse direction: this page writes, the child reads.
  const tx = db.transaction('items', 'readwrite');
  tx.objectStore('items').put({id: 3, text: 'written by the test page'});
  await new Promise(resolve => tx.addEventListener('complete', resolve));
  db.close();
  localStorage.setItem('from-parent', 'hello from the test page');
  const back = await callChild(frame, `localStorage.getItem('from-parent')`);
  assert_equals(back, 'hello from the test page');
  const count = await callChild(frame, `new Promise((resolve, reject) => { const r = indexedDB.open('file-page-db'); r.onsuccess = () => { const c = r.result.transaction('items').objectStore('items').count(); c.onsuccess = () => { r.result.close(); resolve(c.result); }; }; r.onerror = () => reject(r.error); })`);
  assert_equals(count, 3);
}, 'a file: page reads back localStorage and indexedDB data written by another file: page of the same Page');

promise_test(async t => {
  // A deleteDatabase in one page is seen by the other, and a connection of the other page blocks it until closed.
  const frame = await openChild();
  t.add_cleanup(() => frame.remove());
  await callChild(frame, `new Promise(resolve => { const r = indexedDB.open('shared-delete', 1); r.onsuccess = () => { window.held = r.result; window.versionchanges = []; window.held.onversionchange = e => { versionchanges.push([e.oldVersion, e.newVersion]); window.held.close(); }; resolve('open'); }; })`);
  const result = await new Promise(resolve => {
    const r = indexedDB.deleteDatabase('shared-delete');
    r.onsuccess = () => resolve('deleted');
    r.onblocked = () => resolve('blocked');
  });
  assert_equals(result, 'deleted', 'the child closes in versionchange, so the delete is not blocked');
  assert_equals(JSON.stringify(await callChild(frame, 'versionchanges')), '[[1,null]]');
}, 'connections of another file: page receive versionchange');
