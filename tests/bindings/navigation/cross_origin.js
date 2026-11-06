// HTML §7.2.3 from a page's point of view. tests/probes/browser-navigation/cross_origin.js has every property against Chrome.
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
const data = (html) => 'data:text/html,' + encodeURIComponent(html);

promise_test(async function() {
  const f = await frame({src: data('<script>var secret = 1;<\/script>')});
  const w = f.contentWindow;
  assert_equals(f.contentDocument, null);
  assert_equals(w, f.contentWindow, 'the same object each time');
  assert_equals(w, w.window);
  assert_equals(w.closed, false);
  assert_equals(w.length, 0);
  for (const fn of [() => w.document, () => w.secret, () => w.name, () => { w.secret = 2; }, () => w.location.href, () => w.location.pathname, () => { w.location.pathname = '/x'; },
                    () => w.toString(), () => String(w), () => Object.defineProperty(w, 'x', {value: 1}), () => delete w.x])
    assert_throws_dom('SecurityError', fn);
  assert_equals(typeof w.postMessage, 'function');
  assert_equals(typeof w.location.replace, 'function');
  assert_equals(w.then, undefined);
  assert_equals(Object.getPrototypeOf(w), null);
  assert_equals(Object.getPrototypeOf(w.location), null);
  f.remove();
  assert_equals(w.closed, true);
  assert_throws_dom('SecurityError', () => w.document);
}, 'a data: child is cross-origin, and stays safe after removal');

promise_test(async function() {
  const f = await frame({src: data('<script>addEventListener("message", (e) => { let r; try { e.source.document; r = "read"; } catch (x) { r = x.name; } e.source.postMessage([r, e.origin], "*"); });<\/script>')});
  const reply = new Promise((resolve) => {
    const on = (e) => { removeEventListener('message', on); resolve(e); };
    addEventListener('message', on);
  });
  f.contentWindow.postMessage('hi', '*');
  const e = await reply;
  assert_equals(e.source, f.contentWindow, 'a cross-origin MessageEvent.source is the same proxy as contentWindow');
  assert_throws_dom('SecurityError', () => e.source.document);
  assert_equals(e.origin, 'null');
  assert_equals(e.data[0], 'SecurityError', 'the child sees its parent the same way');
  f.remove();
}, 'MessageEvent.source across origins');

promise_test(async function() {
  // The parent may navigate its cross-origin child; the child may not navigate the parent (framebusting) or a sibling.
  const results = new Promise((resolve) => {
    const on = (e) => { removeEventListener('message', on); resolve(e.data); };
    addEventListener('message', on);
  });
  const sibling = await frame({srcdoc: '<p>sibling'});
  const f = await frame({src: data('<script>const r = {}; for (const [n, fn] of [["top", () => { top.location.href = "about:blank#x"; }], ["parent", () => parent.location.replace("about:blank#x")], ["sibling", () => { parent[0].location.href = "about:blank"; }]]) { try { fn(); r[n] = "ok"; } catch (e) { r[n] = e.name; } } parent.postMessage(r, "*");<\/script>')});
  const r = await results;
  assert_equals(JSON.stringify(r), JSON.stringify({top: 'SecurityError', parent: 'SecurityError', sibling: 'SecurityError'}));
  await tick();
  assert_equals(location.href, 'about:blank');
  assert_equals(sibling.contentWindow.location.href, 'about:srcdoc');
  const w = f.contentWindow;
  const done = new Promise((resolve) => {
    const on = () => { f.removeEventListener('load', on); resolve(); };
    f.addEventListener('load', on);
  });
  w.location.href = 'about:blank';
  await done;
  assert_equals(f.contentWindow.location.href, 'about:blank');
  sibling.remove();
  f.remove();
}, 'who may navigate whom');
