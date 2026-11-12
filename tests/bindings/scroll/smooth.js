// Smooth scrolling (CSSOM View §12.2, CSS Overflow 4 `scroll-behavior`): Chrome's ease-in-out curve whose duration grows with
// the square root of the distance (cc::ScrollOffsetAnimationCurve, capped at 0.7 s), `behavior` against the property,
// interruption and retargeting. Frames run on virtual time at 60 Hz.
function makeDoc(t, html, {width = 300, height = 200} = {}) {
  const f = document.createElement('iframe');
  f.setAttribute('width', width);
  f.setAttribute('height', height);
  f.style.cssText = 'border:0;display:block';
  t.add_cleanup(() => f.remove());
  document.body.appendChild(f);
  const d = f.contentDocument;
  d.open();
  d.write('<!doctype html><style>html,body{margin:0}</style>' + html);
  d.close();
  return Promise.resolve(d);
}
const $ = (d, id) => d.getElementById(id);
const frame = (d) => new Promise((r) => d.defaultView.requestAnimationFrame(r));
async function frames(d, n) { for (let i = 0; i < n; i++) await frame(d); }
const event = (target, type) => new Promise((r) => target.addEventListener(type, r, {once: true}));
const tall = '<div style="height:3000px;width:100px"></div>';

promise_test(async (t) => {
  const d = await makeDoc(t, '<style>html{scroll-behavior:smooth}</style>' + tall);
  const w = d.defaultView;
  const end = event(d, 'scrollend');
  w.scrollTo(0, 1000);
  assert_equals(w.scrollY, 0, 'nothing moves synchronously');
  const seen = [];
  const sample = () => seen.push(w.scrollY);
  d.addEventListener('scroll', sample);
  await end;
  assert_equals(w.scrollY, 1000, 'ends at the target');
  assert_true(seen.length > 10, 'moved over many frames, saw ' + seen.length);
  assert_true(seen.length < 45, 'sqrt(1000) = 32 frames, saw ' + seen.length);
  for (let i = 1; i < seen.length; i++) assert_true(seen[i] >= seen[i - 1], 'monotonic');
  assert_true(seen[0] < 100, 'eases in: the first step is small, was ' + seen[0]);
  const mid = seen[Math.floor(seen.length / 2)];
  assert_true(mid > 700 && mid < 950, 'front-loaded: most of the way by the middle of the time, was ' + mid);
}, 'scroll-behavior: smooth on the root animates window.scrollTo and ends with scrollend');

promise_test(async (t) => {
  const d = await makeDoc(t, '<style>html{scroll-behavior:smooth}</style>' + tall);
  const w = d.defaultView;
  w.scrollTo({top: 700, behavior: 'instant'});
  assert_equals(w.scrollY, 700, 'behavior: instant beats the property');
  await event(d, 'scrollend');
  w.scrollBy({top: -200, behavior: 'smooth'});
  assert_equals(w.scrollY, 700);
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 500, 'scrollBy is relative to where the scroll started');
}, 'the behavior option overrides scroll-behavior');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  w.scrollTo({top: 400, behavior: 'smooth'});
  assert_equals(w.scrollY, 0, 'smooth was asked for');
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 400);
  w.scrollTo(0, 100);
  assert_equals(w.scrollY, 100, 'auto + scroll-behavior: auto is instant');
}, 'behavior: smooth animates a document whose scroll-behavior is auto');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="height:40000px;width:100px"></div>');
  const w = d.defaultView;
  const end = event(d, 'scrollend');
  w.scrollTo({top: 30000, behavior: 'smooth'});
  const start = performance.now();
  await end;
  assert_approx_equals(performance.now() - start, 1500, 70, 'a long distance takes the 1.5 s cap (Chrome 155)');
  assert_equals(w.scrollY, 30000);
}, 'a long smooth scroll takes at most 1.5 seconds');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  const end = event(d, 'scrollend');
  w.scrollTo({top: 100, behavior: 'smooth'});
  const start = performance.now();
  await end;
  const took = performance.now() - start;
  assert_approx_equals(took, 200, 40, 'sqrt(100) = 10 frames = 167 ms, plus the frame before scrollend, took ' + took);
}, 'a short smooth scroll takes sqrt(distance) frames');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  let ends = 0;
  d.addEventListener('scrollend', () => ends++);
  w.scrollTo({top: 1000, behavior: 'smooth'});
  await frames(d, 8);
  const partway = w.scrollY;
  assert_true(partway > 0 && partway < 1000);
  w.scrollTo({top: 2000, behavior: 'smooth'});
  await frames(d, 3);
  assert_true(w.scrollY > partway, 'keeps going after the retarget');
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 2000, 'reaches the second target');
  await frames(d, 3);
  assert_equals(ends, 1, 'one scrollend for the whole movement');
}, 'a second smooth scroll retargets the running animation');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  let ends = 0;
  d.addEventListener('scrollend', () => ends++);
  w.scrollTo({top: 1500, behavior: 'smooth'});
  await frames(d, 6);
  w.scrollTo({top: 60, behavior: 'instant'});
  assert_equals(w.scrollY, 60, 'an instant scroll interrupts');
  await frames(d, 40);
  assert_equals(w.scrollY, 60, 'and the animation does not come back');
  assert_equals(ends, 1);
}, 'an instant scroll cancels a smooth one');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto;scroll-behavior:smooth"><div style="height:1000px"></div></div>');
  const s = $(d, 's');
  const end = event(s, 'scrollend');
  s.scrollTo({top: 500});
  assert_equals(s.scrollTop, 0);
  await end;
  assert_equals(s.scrollTop, 500);
  s.scrollBy({top: 100, behavior: 'instant'});
  assert_equals(s.scrollTop, 600);
}, 'an element animates by its own scroll-behavior');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto"><div style="height:1000px"></div></div>');
  const s = $(d, 's');
  let events = 0;
  s.addEventListener('scroll', () => events++);
  s.scrollTo({top: 0, behavior: 'smooth'});
  await frames(d, 5);
  assert_equals(events, 0, 'no movement, no scroll event');
  let ends = 0;
  s.addEventListener('scrollend', () => ends++);
  s.scrollTo({top: 0, behavior: 'smooth'});
  await frames(d, 5);
  assert_equals(ends, 0, 'and no scrollend');
}, 'a smooth scroll to where the box already is does nothing');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto"><div style="height:1000px"></div></div>');
  const s = $(d, 's');
  s.scrollTo({top: 800, behavior: 'smooth'});
  await frames(d, 3);
  s.remove();
  await frames(d, 40);
  assert_equals(s.scrollTop, 0, 'a removed scroller has no layout and stays put');
}, 'removing a scroller during its animation is harmless');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  w.scrollTo({top: 1000, behavior: 'smooth'});
  await frames(d, 3);
  const frameElement = w.frameElement;
  frameElement.remove();
  await frames(document.documentElement.ownerDocument, 1).catch(() => {});
}, 'removing the frame during a smooth scroll is harmless');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  const target = w.scrollY + 1e7;
  w.scrollTo({top: target, behavior: 'smooth'});
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 2800);
  w.scrollTo({top: -50, behavior: 'smooth'});
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 0);
}, 'targets are clamped to the scrollable range');
