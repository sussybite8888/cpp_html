// CSSOM View §4.2. The viewport cannot change from script, so `change` delivery is covered by browser_unit
// (src/browser/test/browser_core_test.cpp); this is the object model.
test(function() {
  const m = matchMedia('(min-width: 100px)');
  assert_true(m instanceof MediaQueryList);
  assert_true(m instanceof EventTarget);
  assert_equals(m.media, '(min-width: 100px)');
  assert_equals(m.matches, true);
  assert_equals(m.onchange, null);
  assert_not_equals(matchMedia('print'), matchMedia('print'), '[NewObject]');
  assert_equals(matchMedia('print').matches, false);
  assert_equals(matchMedia('screen').matches, true);
  assert_equals(matchMedia('(max-width: 100px)').matches, false);
  assert_equals(matchMedia('(prefers-color-scheme: dark)').matches, false);
  assert_equals(matchMedia('(scripting: enabled)').matches, true);
}, 'matches and media');

promise_test(async function() {
  // A child frame's viewport is its owner's box: reading it lays the ancestors out first (Chrome's MediaQueryList::matches).
  const f = document.createElement('iframe');
  f.style.width = '100px';
  document.documentElement.appendChild(f);
  const w = f.contentWindow;
  const kept = w.matchMedia('(min-width: 150px)');
  assert_false(kept.matches, 'not the 300px default before the first layout');
  const changes = [];
  kept.onchange = (e) => changes.push(e.matches);
  await new Promise((r) => w.requestAnimationFrame(r));
  assert_array_equals(changes, [], 'no change: it never matched');
  f.style.width = '600px';
  assert_true(kept.matches);
  assert_true(w.matchMedia('(min-width: 150px)').matches);
  await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
  assert_array_equals(changes, [true], 'a read does not swallow the change event');
  f.remove();
}, 'in a child frame, matchMedia and matches see the size the owner has now');

test(function() {
  assert_equals(matchMedia('not a query (').media, 'not all');
  assert_equals(matchMedia('not a query (').matches, false);
  assert_equals(matchMedia('').media, '');
  assert_equals(matchMedia('').matches, true);
  assert_equals(matchMedia('(MIN-WIDTH:100px) , print').media, '(min-width: 100px), print');
  assert_throws_js(TypeError, () => matchMedia());
}, 'serialization and invalid queries');

test(function() {
  const m = matchMedia('screen');
  const calls = [];
  const f = () => calls.push('f');
  m.addListener(f);
  m.addListener(f);
  m.addEventListener('change', f);
  m.addListener(null);
  m.addEventListener('change', () => calls.push('g'));
  m.onchange = () => calls.push('h');
  assert_equals(typeof m.onchange, 'function');
  m.dispatchEvent(new MediaQueryListEvent('change', {media: 'screen', matches: true}));
  assert_array_equals(calls, ['f', 'g', 'h'], 'addListener is addEventListener("change")');
  calls.length = 0;
  m.removeListener(f);
  m.removeListener(null);
  m.onchange = null;
  m.dispatchEvent(new Event('change'));
  assert_array_equals(calls, ['g']);
  assert_throws_js(TypeError, () => m.addListener(1));
}, 'listeners');

test(function() {
  const e = new MediaQueryListEvent('change', {media: 'x', matches: true, bubbles: true});
  assert_true(e instanceof Event);
  assert_equals(e.media, 'x');
  assert_equals(e.matches, true);
  assert_equals(e.bubbles, true);
  assert_equals(e.type, 'change');
  assert_equals(e.isTrusted, false);
  const d = new MediaQueryListEvent('y');
  assert_equals(d.media, '');
  assert_equals(d.matches, false);
  assert_throws_js(TypeError, () => new MediaQueryListEvent());
}, 'MediaQueryListEvent');
