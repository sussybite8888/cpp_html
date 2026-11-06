// A file: child of a file: page takes the cross-origin path (ARCHITECTURE.md §13). The reference Chrome runs with
// --allow-file-access-from-files, so this probe has no .chrome.json: its expectations are in src/browser/test/navigation_test.cpp.
const f = document.getElementById('f');
const w = f.contentWindow;
const outcome = (fn) => { try { const v = fn(); return v === null ? 'null' : typeof v; } catch (e) { return e.name; } };
const out = {
  contentDocument: f.contentDocument,
  document: outcome(() => w.document),
  name: outcome(() => w.name),
  locationHrefRead: outcome(() => w.location.href),
  replace: outcome(() => w.location.replace),
  postMessage: outcome(() => w.postMessage),
  parentIsObject: outcome(() => w.parent),
  length: w.length,
  closed: w.closed,
  origin: location.origin,
  selfOrigin: self.origin,
};
out.child = await new Promise((resolve) => {
  addEventListener('message', (e) => resolve(e.data));
  w.postMessage('hello', '*');
});
const loaded = new Promise((resolve) => {
  const on = () => { f.removeEventListener('load', on); resolve(); };
  f.addEventListener('load', on);
});
w.location.href = new URL('file_child.html?moved', location.href).href;
await loaded;
out.stale = {closed: w.closed, sameObject: f.contentWindow === w};
// A blank frame stays reachable after its parent writes it, even with every file: document's origin opaque.
const blank = document.createElement('iframe');
document.body.append(blank);
const written = blank.contentDocument;
written.open();
written.write("<script>parent.writtenSaw = parent.document === document ? 'self' : parent.document.title;<\/script>");
written.close();
const blankOpen = {contentDocument: blank.contentDocument === written, contentWindowDocument: blank.contentWindow.document === written, saw: window.writtenSaw};
blank.remove();
out.blankOpen = blankOpen;
return out;
