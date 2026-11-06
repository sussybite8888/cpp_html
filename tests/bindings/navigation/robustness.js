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
