// Child frames seen from Window: length, frames[i], named access, parent/top, frameElement, sizes, load order.
function addFrame(attrs) {
  return new Promise((resolve) => {
    const f = document.createElement('iframe');
    Object.assign(f, attrs);
    f.onload = () => resolve(f);
    document.documentElement.appendChild(f);
  });
}

promise_test(async function() {
  const f = await addFrame({name: 'kid', srcdoc: '<p>x'});
  assert_equals(length, 1);
  const w = f.contentWindow;
  assert_equals(window[0], w, 'indexed access');
  assert_equals(frames[0], w);
  assert_equals(window[1], undefined);
  assert_equals(w.parent, window);
  assert_equals(w.top, window);
  assert_equals(w.frameElement, f);
  assert_equals(w.name, 'kid');
  assert_equals(w.length, 0);
  assert_equals(window.kid, w, 'the frame name is a named property');
  assert_true('kid' in window);
  assert_equals(f.contentDocument.defaultView, w);
  assert_equals(open('', 'kid'), w, 'window.open finds a named frame');
  f.remove();
  assert_equals(length, 0);
  assert_equals(window[0], undefined);
  assert_equals(w.closed, true);
  assert_equals(window.kid, undefined);
}, 'a same-origin srcdoc frame');

promise_test(async function() {
  const f = await addFrame({srcdoc: '<p>x'});
  f.style.cssText = 'width: 200px; height: 100px; padding: 5px; border: 3px solid';
  assert_equals(f.contentWindow.innerWidth, 200);
  assert_equals(f.contentWindow.innerHeight, 100);
  f.style.width = '50px';
  assert_equals(f.contentWindow.innerWidth, 50, 'a forced layout of the child lays out the parent first');
  f.style.display = 'none';
  assert_equals(f.contentWindow.innerWidth, 0);
  f.remove();
}, 'a child viewport is its owner\'s content box');

promise_test(async function() {
  const f = await addFrame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  const log = [];
  const done = new Promise((resolve) => {
    requestAnimationFrame(() => log.push('parent1'));
    w.requestAnimationFrame(() => log.push('child'));
    requestAnimationFrame(() => log.push('parent2'));
    setTimeout(() => resolve(), 50);
  });
  await done;
  assert_array_equals(log, ['parent1', 'parent2', 'child'], 'each document runs its callbacks in tree order');
  f.remove();
}, 'animation frames run per document in tree order');

promise_test(async function() {
  const f = await addFrame({srcdoc: '<p>x'});
  const w = f.contentWindow;
  w.frameTimer = 0;
  w.setTimeout(() => { w.frameTimer = 1; }, 1000);
  let raf = false;
  w.requestAnimationFrame(() => { raf = true; });
  const keep = w.document;
  f.remove();
  await new Promise((r) => setTimeout(r, 1100));
  assert_equals(w.frameTimer, 0, 'timers die with the document');
  assert_false(raf);
  assert_equals(keep.defaultView, null);
  assert_equals(w.setTimeout(() => {}, 0), 0, 'a detached window starts no timer');
  assert_equals(w.requestAnimationFrame(() => {}), 0);
  assert_equals(w.requestIdleCallback(() => {}), 0);
  assert_equals(w.innerWidth, 0);
  assert_equals(w.parent, null);
  assert_equals(w.top, null);
  assert_equals(w.frameElement, null);
}, 'a removed frame leaves a detached window');
