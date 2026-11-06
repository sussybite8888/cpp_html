// Child frames through html::FrameOwnerHost: load event coupling, srcdoc, about:blank, javascript: URLs, sandboxing, removal.
const tick = (ms = 20) => new Promise((r) => setTimeout(r, ms));
function frame(attrs, place) {
  return new Promise((resolve) => {
    const f = document.createElement('iframe');
    Object.assign(f, attrs);
    const on = () => { f.removeEventListener('load', on); resolve(f); };
    f.addEventListener('load', on);
    (place || document.documentElement).appendChild(f);
  });
}
const loaded = (f) => new Promise((resolve) => {
  const on = () => { f.removeEventListener('load', on); resolve(); };
  f.addEventListener('load', on);
});

test(function() {
  const f = document.createElement('iframe');
  document.documentElement.appendChild(f);
  const d = f.contentDocument;
  assert_equals(d.readyState, 'complete', 'the initial about:blank is complete at once');
  assert_equals(d.documentElement.outerHTML, '<html><head></head><body></body></html>');
  assert_equals(d.compatMode, 'BackCompat');
  assert_equals(d.URL, 'about:blank');
  assert_equals(f.contentWindow.location.href, 'about:blank');
  f.remove();
}, 'the initial about:blank');

promise_test(async function() {
  window.srcdocInfo = null;
  const f = await frame({srcdoc: '<!doctype html><script>parent.srcdocInfo = [location.href, document.baseURI, document.compatMode, self.origin === parent.origin];<\/script>'});
  assert_equals(JSON.stringify(window.srcdocInfo), JSON.stringify(['about:srcdoc', 'about:blank', 'CSS1Compat', true]));
  const done = loaded(f);
  f.srcdoc = '<p id=two>second';
  await done;
  assert_true(!!f.contentDocument.getElementById('two'));
  const removed = loaded(f);
  f.removeAttribute('srcdoc');
  await removed;
  assert_equals(f.contentWindow.location.href, 'about:blank');
  f.remove();
}, 'srcdoc: navigated, replaced and removed');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  let loads = 0;
  f.addEventListener('load', () => { loads++; });
  const w = f.contentWindow;
  w.location.hash = 'x';
  await tick();
  assert_equals(loads, 0, 'a fragment navigation loads nothing');
  const done = loaded(f);
  w.location.href = 'about:blank';
  await done;
  await tick();
  assert_equals(loads, 1, 'a later navigation fires load at the owner again');
  f.remove();
}, 'load at the owner');

promise_test(async function() {
  let loads = 0;
  window.ran = [];
  const f = document.createElement('iframe');
  f.addEventListener('load', () => { loads++; });
  f.src = "javascript:parent.ran.push(location.href);void 0";
  document.documentElement.appendChild(f);
  assert_equals(window.ran.length, 0, 'in a task');
  await tick();
  assert_equals(window.ran.join(), 'about:blank');
  assert_equals(loads, 1);
  const done = loaded(f);
  f.contentWindow.location.href = "javascript:'<p id=fromjs>from a string</p>'";
  await done;
  assert_true(!!f.contentDocument.getElementById('fromjs'));
  assert_equals(f.contentWindow.location.href, 'about:blank', 'the URL stays');
  f.contentWindow.location.href = 'javascript:not valid syntax(';
  f.contentWindow.location.href = 'javascript:throw new Error("from a URL")';
  await tick();
  f.contentWindow.location.href = 'javascript:%27%3Cb%20id=enc%3E%3C/b%3E%27';
  await tick();
  assert_true(!!f.contentDocument.getElementById('enc'), 'percent-decoded');
  f.remove();
}, 'javascript: URLs');

promise_test(async function() {
  window.scriptRan = false;
  const none = await frame({srcdoc: '<script>parent.scriptRan = true;<\/script><p onclick="parent.scriptRan = true">x', sandbox: 'allow-same-origin'});
  assert_false(window.scriptRan, 'no scripts');
  none.contentDocument.querySelector('p').click();
  assert_false(window.scriptRan, 'no handlers');
  none.contentWindow.location.href = 'javascript:parent.scriptRan = true';
  await tick();
  assert_false(window.scriptRan, 'no javascript: URLs');
  none.remove();
  const forms = await frame({srcdoc: '<form id=f action="about:blank"></form>', sandbox: 'allow-same-origin'});
  forms.contentDocument.getElementById('f').submit();
  await tick();
  assert_equals(forms.contentWindow.location.href, 'about:srcdoc', 'no forms');
  forms.remove();
  // The sandbox of an outer frame reaches frames inside it.
  window.nestedRan = false;
  const outer = await frame({srcdoc: '<iframe srcdoc="<script>top.nestedRan = true;<\/script>"></iframe>', sandbox: 'allow-same-origin'});
  await tick(50);
  assert_false(window.nestedRan, 'inherited');
  outer.remove();
}, 'sandboxing flags');

test_skip_until('browser-core', function() {
  // Frame::isSameOrigin walks up from an about: document to its parent without looking at the frame's sandbox flags, so two opaque
  // origins compare equal here. tests/probes/browser-navigation/navigation.js has the same case under an http parent, where it holds.
  const opaque = document.createElement('iframe');
  opaque.sandbox = 'allow-scripts';
  document.documentElement.appendChild(opaque);
  const seen = opaque.contentDocument;
  opaque.remove();
  assert_equals(seen, null, 'an opaque origin');
}, 'a sandboxed srcdoc child of an opaque parent is cross-origin');

promise_test(async function() {
  // Removing a frame mid-load: nothing hangs, the parent's load is not held.
  const f = document.createElement('iframe');
  f.srcdoc = '<p>x';
  document.documentElement.appendChild(f);
  f.remove();
  await tick();
  // Reinserting creates a new browsing context.
  const g = document.createElement('iframe');
  document.documentElement.appendChild(g);
  const w = g.contentWindow;
  g.remove();
  assert_true(w.closed);
  document.documentElement.appendChild(g);
  assert_true(g.contentWindow !== w);
  assert_false(g.contentWindow.closed);
  g.remove();
}, 'removal');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  const log = [];
  for (const type of ['beforeunload', 'pagehide', 'unload']) w.addEventListener(type, (e) => log.push(type + ':' + (e.persisted === undefined ? '-' : e.persisted)));
  w.document.addEventListener('visibilitychange', () => log.push('visibility:' + w.document.visibilityState));
  const done = loaded(f);
  f.srcdoc = '<p>y';
  await done;
  assert_equals(log.join(), 'beforeunload:-,pagehide:false,visibility:hidden,unload:-');
  f.remove();
}, 'unloading in order');

promise_test(async function() {
  // HTML §7.4.2.4 "unload": a navigated-away document's tasks and timers are gone.
  window.lateTimer = window.lateFrame = 0;
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  w.setTimeout(() => { window.lateTimer++; }, 40);
  w.requestAnimationFrame(() => { window.lateFrame++; });
  const done = loaded(f);
  f.srcdoc = '<p>y';
  await done;
  await tick(100);
  assert_equals(window.lateTimer, 0);
  assert_equals(window.lateFrame, 0);
  f.remove();
}, 'the tasks of a navigated-away document are cancelled');

promise_test(async function() {
  // The classic widget: the frame's initial document written by its parent. tests/probes/browser-navigation/navigation.js has this under
  // an http parent, where a lost origin shows.
  const f = document.createElement('iframe');
  document.documentElement.appendChild(f);
  await tick();
  let loads = 0;
  f.onload = () => loads++;
  const d = f.contentDocument;
  d.open();
  d.write('<script>parent.writtenFrom = document;<\/script><p id=w>written');
  assert_equals(window.writtenFrom, d);
  assert_equals(loads, 0, 'not before close()');
  d.close();
  await tick();
  assert_equals(loads, 1);
  assert_equals(d.readyState, 'complete');
  assert_equals(f.contentDocument, d);
  assert_equals(f.contentWindow.document, d);
  d.open();
  d.write('<p>again');
  d.close();
  await tick();
  assert_equals(loads, 2);
  // Opening a document from the frame's own load handler completes it without another load event.
  f.onload = () => {
    if (++loads > 3) return;
    d.open();
    d.write('<p>inner');
    d.close();
  };
  d.open();
  d.close();
  await tick();
  assert_equals(loads, 3);
  assert_equals(d.readyState, 'complete');
  f.remove();
}, 'document.open on the initial document of a frame fires load at its owner');

promise_test(async function() {
  // A navigation under way ends with document.open(), and an open with no close() has no load event.
  const f = document.createElement('iframe');
  f.src = 'data:text/html,<p id=navigated>';
  document.documentElement.appendChild(f);
  let loads = 0;
  f.addEventListener('load', () => loads++);
  const d = f.contentDocument;
  d.write('<p id=mine>');
  await tick(50);
  assert_equals(f.contentDocument, d);
  assert_true(!!d.getElementById('mine'));
  assert_equals(loads, 0);
  assert_equals(d.readyState, 'loading');
  d.close();
  await tick();
  assert_equals(loads, 1);
  f.remove();
}, 'document.open cancels a navigation of the frame');

promise_test(async function() {
  // document.open() on a frame: the same document, complete in the end, and its load event fires again.
  const f = await frame({srcdoc: '<p>x'});
  await tick();
  const d = f.contentDocument;
  d.open();
  assert_equals(d.readyState, 'loading');
  let windowLoad = 0;
  f.contentWindow.addEventListener('load', () => windowLoad++);
  d.write('<p id=w>written');
  d.close();
  await tick();
  assert_equals(d.readyState, 'complete');
  assert_equals(windowLoad, 1);
  assert_equals(f.contentDocument, d);
  assert_true(!!d.getElementById('w'));
  f.remove();
}, 'document.open on a frame');

promise_test(async function() {
  // window.stop in a frame still parsing: no load event, and the rest of the document is dropped.
  window.stopped = [];
  const f = document.createElement('iframe');
  f.srcdoc = '<script>addEventListener("load", () => parent.stopped.push("load"));stop();parent.stopped.push(document.readyState);<\/script><p id=dropped>x';
  document.documentElement.appendChild(f);
  await tick(50);
  assert_equals(window.stopped.join(), 'complete');
  assert_equals(f.contentDocument.getElementById('dropped'), null);
  f.remove();
}, 'window.stop');
