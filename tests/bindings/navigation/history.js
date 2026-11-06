// HTML §7.2.5 History on frames of the about:blank test page: state as a structured clone, the URL rules, popstate, joint history.
function frame(attrs) {
  return new Promise((resolve) => {
    const f = document.createElement('iframe');
    Object.assign(f, attrs);
    const on = () => { f.removeEventListener('load', on); resolve(f); };
    f.addEventListener('load', on);
    document.documentElement.appendChild(f);
  });
}
const tick = () => new Promise((r) => setTimeout(r, 20));
// A DOMException of another realm (the frame's own History throws in the frame's realm).
function assert_throws_in(w, name, fn) {
  try {
    fn();
  } catch (e) {
    assert_equals(e.name, name);
    return;
  }
  assert_true(false, 'expected ' + name);
}

test(function() {
  assert_true(history instanceof History);
  assert_equals(history.state, null);
  assert_equals(history.scrollRestoration, 'auto');
  assert_true(history.length >= 1);
  assert_throws_js(TypeError, () => history.pushState());
  assert_throws_js(TypeError, () => history.pushState(1));
  assert_throws_dom('DataCloneError', () => history.replaceState(function() {}, ''));
  assert_throws_dom('DataCloneError', () => history.replaceState(Symbol('x'), ''));
  assert_throws_dom('SecurityError', () => history.replaceState(null, '', 'http://a.test/'));
  assert_throws_dom('SecurityError', () => history.replaceState(null, '', 'about:srcdoc'));
  assert_equals(location.href, 'about:blank');
}, 'errors');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  const h = w.history;
  const length = h.length;
  const state = {a: [1, {b: new Date(5)}], m: new Map([[1, 2]])};
  h.pushState(state, '', 'about:srcdoc#pushed');
  assert_equals(h.length, length + 1);
  assert_equals(w.location.hash, '#pushed');
  assert_true(h.state !== state, 'a clone');
  assert_equals(h.state, h.state, 'the same clone each time');
  assert_equals(h.state.a[1].b.getTime(), 5);
  assert_equals(h.state.m.get(1), 2);
  assert_equals(Object.getPrototypeOf(h.state), w.Object.prototype, 'in the frame\'s realm');
  h.replaceState('replaced', '', null);
  assert_equals(h.length, length + 1);
  assert_equals(h.state, 'replaced');
  assert_equals(w.location.hash, '#pushed', 'a null URL keeps it');
  h.replaceState(undefined, '', undefined);
  assert_equals(h.state, undefined);
  // A srcdoc document's base URL is its parent's, so a relative URL does not stay in the document.
  assert_throws_in(w, 'SecurityError', () => h.replaceState(null, '', ''));
  assert_throws_in(w, 'SecurityError', () => h.replaceState(null, '', '#relative'));
  assert_equals(w.location.hash, '#pushed');
  f.remove();
}, 'pushState and replaceState');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  const h = w.history;
  const events = [];
  w.addEventListener('popstate', (e) => { events.push(['pop', e.state, e.state === h.state, e instanceof w.PopStateEvent, e.bubbles, e.cancelable]); });
  w.addEventListener('hashchange', (e) => events.push(['hash', e.oldURL, e.newURL, e instanceof w.HashChangeEvent]));
  const base = h.length;
  h.pushState('one', '', 'about:srcdoc#a');
  h.pushState('two', '', 'about:srcdoc#b');
  assert_equals(events.length, 0, 'pushing fires nothing');
  h.back();
  assert_equals(w.location.hash, '#b', 'a traversal happens later');
  await tick();
  assert_equals(w.location.hash, '#a');
  assert_equals(h.state, 'one');
  assert_equals(JSON.stringify(events), JSON.stringify([['pop', 'one', true, true, false, false], ['hash', 'about:srcdoc#b', 'about:srcdoc#a', true]]));
  events.length = 0;
  h.go(1);
  await tick();
  assert_equals(h.state, 'two');
  assert_equals(events.length, 2);
  events.length = 0;
  h.go(100);
  h.go(-100);
  await tick();
  assert_equals(events.length, 0, 'beyond either end nothing happens');
  assert_equals(w.location.hash, '#b');
  // A fragment navigation: popstate at once with a null state, hashchange later, a new entry only for a new URL.
  w.location.hash = 'c';
  assert_equals(JSON.stringify(events), JSON.stringify([['pop', null, true, true, false, false]]));
  await tick();
  assert_equals(events.length, 2);
  assert_equals(h.length, base + 3);
  events.length = 0;
  w.location.href = w.location.href;
  assert_equals(h.length, base + 3, 'the same URL replaces');
  await tick();
  assert_equals(events.length, 1, 'with no hashchange');
  f.remove();
}, 'traversal and fragment navigation events');

promise_test(async function() {
  const a = await frame({srcdoc: '<p>a'});
  const b = await frame({srcdoc: '<p>b'});
  const base = history.length;
  a.contentWindow.history.pushState(1, '', 'about:srcdoc#a1');
  b.contentWindow.history.pushState(2, '', 'about:srcdoc#b1');
  assert_equals(history.length, base + 2);
  assert_equals(a.contentWindow.history.length, base + 2, 'one length for the whole page');
  b.contentWindow.history.back();
  await tick();
  assert_equals(b.contentWindow.location.hash, '');
  assert_equals(a.contentWindow.location.hash, '#a1', 'only the frame that changed at this step moves');
  history.back();
  await tick();
  assert_equals(a.contentWindow.location.hash, '');
  history.go(2);
  await tick();
  assert_equals(a.contentWindow.location.hash, '#a1');
  assert_equals(b.contentWindow.location.hash, '#b1');
  a.remove();
  b.remove();
  assert_equals(history.length, base + 2, 'removing a frame keeps its steps');
}, 'history is joint across frames');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const h = f.contentWindow.history;
  h.scrollRestoration = 'manual';
  assert_equals(h.scrollRestoration, 'manual');
  h.scrollRestoration = 'nonsense';
  assert_equals(h.scrollRestoration, 'manual', 'an invalid value is ignored');
  h.pushState(null, '', 'about:srcdoc#x');
  assert_equals(h.scrollRestoration, 'manual', 'a pushed entry inherits it');
  h.back();
  await tick();
  h.scrollRestoration = 'auto';
  assert_equals(h.scrollRestoration, 'auto');
  f.remove();
}, 'scrollRestoration');

promise_test(async function() {
  const f = await frame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  const h = w.history;
  f.remove();
  for (const fn of [() => h.length, () => h.state, () => h.scrollRestoration, () => { h.scrollRestoration = 'auto'; }, () => h.go(1), () => h.back(), () => h.forward(), () => h.pushState(1, ''), () => h.replaceState(1, '')])
    assert_throws_in(w, 'SecurityError', fn);
}, 'a History whose document is gone throws');
