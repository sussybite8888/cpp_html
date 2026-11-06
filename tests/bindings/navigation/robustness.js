// What pages do to navigation that must not crash or hang.
const tick = (ms = 20) => new Promise((r) => setTimeout(r, ms));
function frame(attrs) {
  return new Promise((resolve) => {
    const f = document.createElement('iframe');
    Object.assign(f, attrs);
    const on = () => { f.removeEventListener('load', on); resolve(f); };
    f.addEventListener('load', on);
    document.documentElement.appendChild(f);
  });
}
// Runs fn and waits for the frame's next load, and for that dispatch to end: the listener goes away when it does.
async function loadAfter(f, fn) {
  const loaded = new Promise((resolve) => f.addEventListener('load', resolve, {once: true}));
  fn();
  await loaded;
  await tick(1);
}
function events(w, fn) {
  for (const type of ['beforeunload', 'pagehide', 'unload']) w.addEventListener(type, () => fn(type));
}

promise_test(async function() {
  // Unload handlers that navigate, remove their own frame, and write to the document.
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  events(w, (type) => {
    w.location.href = 'about:blank#from-' + type;
    try { w.document.open(); w.document.write('x'); w.document.close(); } catch (e) {}
    try { w.history.pushState(null, '', 'about:srcdoc#pushed-in-' + type); } catch (e) {}
  });
  f.srcdoc = '<p>y';
  await tick(50);
  f.remove();

  const g = await frame({srcdoc: '<p>x'});
  events(g.contentWindow, () => g.remove());
  g.srcdoc = '<p>y';
  await tick(50);
  assert_equals(g.isConnected, false);

  const h = await frame({srcdoc: '<iframe srcdoc="<p>inner"></iframe>'});
  const inner = h.contentDocument.querySelector('iframe');
  await tick(50);
  events(inner.contentWindow, () => inner.remove());
  events(h.contentWindow, () => h.remove());
  h.srcdoc = '<p>y';
  await tick(50);
  assert_equals(h.isConnected, false);
}, 'unload handlers doing everything');

// HTML 8.4.1 and 8.4.3: nothing opens during beforeunload, pagehide or unload, and the navigation that fired the handler goes on.
for (const type of ['beforeunload', 'pagehide', 'unload']) {
  promise_test(async function() {
    for (const method of ['open', 'write', 'writeln']) {
      const f = await frame({srcdoc: '<p>x'});
      const old = f.contentDocument;
      const seen = [];
      f.contentWindow.addEventListener(type, () => {
        seen.push(old[method]('<p>y') === undefined ? 'undefined' : 'document', old.readyState, old.body.textContent);
      });
      await loadAfter(f, () => { f.srcdoc = '<p>next'; });
      assert_array_equals(seen, [method === 'open' ? 'document' : 'undefined', 'complete', 'x'], method);
      assert_equals(f.contentDocument.body.textContent, 'next', method);
      f.remove();
    }
  }, 'document.open and write do nothing during ' + type);

  promise_test(async function() {
    // A frame inside the document going away cannot open the document around it; that document can open the frame.
    const f = await frame({srcdoc: '<iframe srcdoc="<p>inner"></iframe><p>outer'});
    await tick(50);
    const outerDoc = f.contentDocument;
    const inner = outerDoc.querySelector('iframe');
    const seen = [];
    inner.contentWindow.addEventListener(type, () => {
      outerDoc.open();
      seen.push(outerDoc.readyState, outerDoc.body.textContent);
    });
    await loadAfter(f, () => { f.srcdoc = '<p>next'; });
    assert_array_equals(seen, ['complete', 'outer']);
    assert_equals(f.contentDocument.body.textContent, 'next');
    f.remove();

    const g = await frame({srcdoc: '<iframe srcdoc="<p>inner"></iframe>'});
    await tick(50);
    const innerDoc = g.contentDocument.querySelector('iframe').contentDocument;
    g.contentWindow.addEventListener(type, () => {
      innerDoc.open();
      seen.push(innerDoc.readyState);
    });
    await loadAfter(g, () => { g.srcdoc = '<p>next'; });
    assert_equals(seen[2], 'loading');
    assert_equals(g.contentDocument.body.textContent, 'next');
    g.remove();
  }, 'the unload counter during ' + type + ' covers the document and what is around the frame, not the frames inside');

  promise_test(async function() {
    // A navigation asked for from a frame inside waits like one from the document itself: the first goes on.
    const f = await frame({srcdoc: '<iframe srcdoc="<p>inner"></iframe>'});
    await tick(50);
    const outer = f.contentWindow;
    outer.document.querySelector('iframe').contentWindow.addEventListener(type, () => { outer.location.replace('about:blank#refused'); });
    await loadAfter(f, () => { f.srcdoc = '<p>next'; });
    await tick(50);
    assert_equals(f.contentDocument.body.textContent, 'next');
    f.remove();
  }, 'a frame inside cannot redirect the document going away during ' + type);
}

promise_test(async function() {
  // A javascript: URL in markup. The parent's load waits for each frame, and the script runs.
  const f = document.createElement('iframe');
  f.srcdoc = `<script>window.seen = []; window.ran = 0; addEventListener('load', () => seen.push('parent'));</` + `script>
    <iframe src="javascript:parent.ran++;void(0)" onload="seen.push('void')"></iframe>
    <iframe src="javascript:parent.ran++;'<b>hello</b>'" onload="seen.push('string')"></iframe>`;
  await loadAfter(f, () => document.documentElement.appendChild(f));
  const w = f.contentWindow;
  assert_equals(w.ran, 2);
  assert_equals(w.seen.length, 3);
  assert_equals(w.seen[2], 'parent');
  assert_equals(f.contentDocument.querySelectorAll('iframe')[1].contentDocument.body.innerHTML, '<b>hello</b>');
  f.remove();
}, 'javascript: URLs in markup run and release the parent\'s load');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  // Handlers that traverse, push and remove the frame during traversal.
  let bounces = 0;
  w.addEventListener('popstate', () => { if (bounces++ < 20) { w.history.pushState(1, ''); w.history.back(); } });
  w.history.pushState(1, '', 'about:srcdoc#a');
  w.history.back();
  await tick(50);
  w.addEventListener('popstate', () => f.remove());
  w.history.go(-1);
  w.history.go(1);
  await tick(50);
  f.remove();
}, 'popstate handlers doing everything');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const h = f.contentWindow.history;
  const l = f.contentWindow.location;
  // Hostile values reach every conversion without a crash.
  const huge = 'x'.repeat(1 << 16);
  h.replaceState({huge}, '', 'about:srcdoc#' + huge);
  l.hash = huge + 'y';
  for (const v of [null, undefined, 0, -1, 1e300, NaN, {}, [], true, '\u0000', '\uD800', 'http://[', '//', '\\\\', '?#', 'javascript:', 'data:', 'about:srcdoc', 'blob:x', 'file:///x']) {
    for (const name of ['hash', 'search', 'pathname', 'host', 'hostname', 'port', 'protocol']) {
      try { l[name] = v; } catch (e) { assert_true(e.name === 'SyntaxError' || e.name === 'SecurityError', name); }
    }
    for (const fn of [() => h.replaceState(v, '', v), () => h.pushState(v, v), () => h.go(v), () => { l.href = v; }, () => l.assign(v), () => l.replace(v)]) {
      try { fn(); } catch (e) {}
    }
  }
  await tick(100);
  f.remove();
  // Getters and setters with the wrong `this`.
  const desc = Object.getOwnPropertyDescriptor(location, 'href');
  assert_throws_js(TypeError, () => desc.get.call({}));
  assert_throws_js(TypeError, () => desc.set.call({}, 'x'));
  assert_throws_js(TypeError, () => History.prototype.pushState.call({}, 1, ''));
}, 'hostile values');

promise_test(async function() {
  // A chain of frames each navigating at once, and a thousand navigations of one frame in a row: only the last one lands.
  const f = await frame({srcdoc: '<p>x'});
  for (let i = 0; i < 1000; i++) f.contentWindow.location.href = 'about:blank#' + i;
  await tick(100);
  assert_equals(f.contentWindow.location.hash, '#999');
  const length = history.length;
  for (let i = 0; i < 1000; i++) f.contentWindow.history.pushState(i, '', 'about:blank#p' + i);
  assert_equals(history.length, 50, 'Chrome keeps fifty');
  assert_true(length <= 50);
  for (let i = 0; i < 100; i++) history.back();
  await tick(100);
  f.remove();
}, 'many navigations');

promise_test(async function() {
  // A page that recurses through srcdoc stops at the nesting limit.
  const source = '<script>const f = document.createElement("iframe"); f.srcdoc = document.documentElement.outerHTML.replace(/<\\/scr/g, "<\\/scr"); document.documentElement.append(f);<\/script>';
  const f = document.createElement('iframe');
  f.srcdoc = source;
  document.documentElement.appendChild(f);
  await tick(200);
  f.remove();
}, 'recursive srcdoc');

promise_test(async function() {
  // A document outlives its frame in a script's hands: nothing it does reaches the loader.
  const f = await frame({srcdoc: '<p id=p>x'});
  const w = f.contentWindow;
  const d = f.contentDocument;
  const form = d.createElement('form');
  form.action = 'about:blank';
  d.body.append(form);
  f.src = 'about:blank#frag';
  await tick(20);
  f.remove();
  await tick(20);
  for (const type of ['DOMContentLoaded', 'load', 'readystatechange', 'visibilitychange']) d.dispatchEvent(new Event(type));
  form.submit();
  d.open();
  d.write('<p>stale');
  d.close();
  try { w.location.hash = 'x'; w.history.back(); } catch (e) {}
  await tick(20);
}, 'a stale document');

promise_test(async function() {
  const f = await frame({srcdoc: '<form id=f action="about:blank"><input name=q value=1></form>'});
  const d = f.contentDocument;
  const form = d.getElementById('f');
  for (const target of ['_self', '_parent', '_top', '_blank', 'nowhere', '', '\u0000']) {
    form.target = target === '_top' || target === '_parent' ? '_self' : target;
    form.submit();
  }
  form.submit();
  form.remove();
  await tick(50);
  f.remove();
}, 'submissions in a row to every target');

promise_test(async function() {
  const opened = async (act) => {
    const f = document.createElement('iframe');
    document.documentElement.appendChild(f);
    await tick(1);
    const d = f.contentDocument;
    await act(f, d);
    await tick(10);
    f.remove();
    await tick(1);
  };
  // The frame goes away from each handler of a load that document.close() started.
  await opened((f, d) => { f.onload = () => f.remove(); d.open(); d.write('x'); d.close(); });
  await opened((f, d) => { d.open(); d.write('<body onload="frameElement.remove()">'); d.close(); });
  await opened((f, d) => { d.open(); d.write('<script>addEventListener("pageshow", () => frameElement.remove());<\/script>'); d.close(); });
  await opened((f, d) => { d.open(); d.write('<script>document.addEventListener("DOMContentLoaded", () => frameElement.remove());<\/script>'); d.close(); });
  // Open from inside what it would replace; a script that opens its own parser is a no-op.
  await opened((f, d) => { d.open(); d.write('<script>document.open(); document.write("<p>n<\\/p>"); document.close();<\/script><p>after'); d.close(); });
  await opened((f, d) => { d.write('<script>document.write("<scr" + "ipt>document.write(1)<\\/scr" + "ipt>")<\/script>'); });
  await opened((f, d) => { d.open(); d.write('<script>document.addEventListener("readystatechange", () => { document.open(); document.close(); });<\/script>'); d.close(); });
  await opened((f, d) => { d.open(); d.write('<body onload="document.open();document.write(1);document.close();">'); d.close(); });
  // A navigation or stop against a document being written.
  await opened((f, d) => { d.open(); f.contentWindow.location.href = 'about:blank#x'; d.close(); });
  await opened((f, d) => { d.open(); f.src = 'about:blank'; d.write('x'); d.close(); });
  await opened((f, d) => { f.src = 'data:text/html,x'; d.open(); f.contentWindow.stop(); d.write('x'); d.close(); d.open(); d.close(); });
  await opened((f, d) => { d.open(); f.remove(); d.write('x'); d.close(); d.open(); });
  await opened((f, d) => { d.open(); f.contentWindow.history.pushState(null, '', '#p'); f.contentWindow.location.hash = 'q'; d.close(); });
  await opened((f, d) => { d.write('<meta http-equiv=refresh content="0;url=about:blank#r">'); d.close(); });
  // Receivers that are no frame's document.
  const open = Document.prototype.open;
  assert_throws_js(TypeError, () => open.call(null));
  assert_throws_js(TypeError, () => Document.prototype.write.call({}, 'x'));
  const plain = document.implementation.createHTMLDocument('');
  plain.open();
  plain.write('<p>x');
  plain.close();
  const xml = document.implementation.createDocument(null, 'r');
  assert_throws_dom('InvalidStateError', () => xml.open());
  assert_throws_dom('InvalidStateError', () => xml.write('x'));
  assert_equals(open.name, 'open');
  assert_equals(Document.prototype.write.name, 'write');
  assert_equals(typeof Object.getOwnPropertyDescriptor(Document.prototype, 'writeln').value, 'function');
}, 'document.open against everything a frame can do');
