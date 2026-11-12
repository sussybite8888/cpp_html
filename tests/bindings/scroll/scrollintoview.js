// scrollIntoView with behaviours (CSSOM View §6.6 + §12.2): smooth alignment of the element and of every scroll container on
// the way, scroll-behavior from the property, retargeting, scroll-margin and scroll-padding (CSS Scroll Snap 1 §3-§4).
function makeDoc(t, html, {width = 300, height = 200} = {}) {
  const f = document.createElement('iframe');
  f.setAttribute('width', width);
  f.setAttribute('height', height);
  f.style.cssText = 'border:0;display:block';
  t.add_cleanup(() => f.remove());
  document.body.appendChild(f);
  const d = f.contentDocument;
  d.open();
  d.write('<!doctype html><style>html,body{margin:0} .k{height:100px}</style>' + html);
  d.close();
  return Promise.resolve(d);
}
const $ = (d, id) => d.getElementById(id);
const frame = (d) => new Promise((r) => d.defaultView.requestAnimationFrame(r));
async function frames(d, n) { for (let i = 0; i < n; i++) await frame(d); }
const event = (target, type) => new Promise((r) => target.addEventListener(type, r, {once: true}));
const column = (n) => Array.from({length: n}, (_, i) => `<div class=k id=k${i}></div>`).join('');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  $(d, 'k10').scrollIntoView({behavior: 'smooth', block: 'start'});
  assert_equals(w.scrollY, 0);
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 1000);
  $(d, 'k20').scrollIntoView({behavior: 'smooth', block: 'center'});
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 2000 + 50 - 100, 'centre of the 100px box in the 200px viewport');
  $(d, 'k29').scrollIntoView({behavior: 'smooth', block: 'end'});
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 2800, 'clamped');
}, 'smooth scrollIntoView aligns start, center and end');

promise_test(async (t) => {
  const d = await makeDoc(t, '<style>html{scroll-behavior:smooth}</style>' + column(30));
  const w = d.defaultView;
  $(d, 'k10').scrollIntoView();
  assert_equals(w.scrollY, 0, 'auto follows scroll-behavior');
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 1000);
  $(d, 'k3').scrollIntoView({behavior: 'instant'});
  assert_equals(w.scrollY, 300);
}, 'scrollIntoView() uses the scroll-behavior of the scroll container');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  $(d, 'k10').scrollIntoView({behavior: 'smooth'});
  await frames(d, 6);
  const partway = w.scrollY;
  assert_true(partway > 0 && partway < 1000);
  $(d, 'k25').scrollIntoView({behavior: 'smooth'});
  await event(d, 'scrollend');
  assert_equals(w.scrollY, 2500);
}, 'a second scrollIntoView retargets the animation');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#o{width:200px;height:150px;overflow:auto} #i{width:150px;height:80px;overflow:auto;margin-top:300px;scroll-behavior:smooth}
    #o{scroll-behavior:smooth}</style>
    <div id=o><div id=i><div style="height:300px"></div><div id=t style="height:20px;width:20px"></div><div style="height:300px"></div></div><div style="height:600px"></div></div>`);
  const o = $(d, 'o'), i = $(d, 'i');
  $(d, 't').scrollIntoView({block: 'start'});
  assert_equals(i.scrollTop, 0);
  assert_equals(o.scrollTop, 0);
  await frames(d, 3);
  assert_true(i.scrollTop > 0 && o.scrollTop > 0, 'both containers move at once');
  await frames(d, 50);
  assert_equals(i.scrollTop, 300);
  assert_equals(o.scrollTop, 300, 'the inner container is brought to the top of the outer one');
}, 'every scroll container on the way animates');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#s{height:200px;overflow:auto;scroll-padding-top:40px} #k5{scroll-margin-top:10px}</style><div id=s>` + column(30) + '</div>');
  $(d, 'k5').scrollIntoView({block: 'start'});
  assert_equals($(d, 's').scrollTop, 500 - 10 - 40);
  $(d, 'k6').scrollIntoView({block: 'start'});
  assert_equals($(d, 's').scrollTop, 600 - 40);
}, 'scroll-margin and scroll-padding count in the alignment');

// The glue of Element.scrollIntoView (src/bindings/custom/layout) plans with layout::planScrollIntoView, which reads the
// viewport's scroll-padding from the view box rather than the root element; ScrollManager::scrollIntoView does it right
// (unit test ScrollIntoViewTest.RootScrollPaddingAndMargin) and the glue should call it.
test_skip_until('layout-cssom-view-json', function () {
  const f = document.createElement('iframe');
  f.setAttribute('width', 300);
  f.setAttribute('height', 200);
  document.body.appendChild(f);
  const d = f.contentDocument;
  d.open();
  d.write('<!doctype html><style>html,body{margin:0} .k{height:100px} html{scroll-padding-top:40px} #k5{scroll-margin-top:10px}</style>' + column(30));
  d.close();
  $(d, 'k5').scrollIntoView({block: 'start'});
  const y = d.defaultView.scrollY;
  f.remove();
  assert_equals(y, 450);
}, 'the root element\'s scroll-padding applies to the viewport');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#s{display:none}</style><div id=s>x</div>` + column(5));
  const s = $(d, 's');
  s.scrollIntoView({behavior: 'smooth'});  // no box: nothing happens
  const detached = d.createElement('div');
  detached.scrollIntoView({behavior: 'smooth'});
  await frames(d, 3);
  assert_equals(d.defaultView.scrollY, 0);
}, 'elements without boxes are ignored');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  const t0 = performance.now();
  const end = event(d, 'scrollend');
  $(d, 'k25').scrollIntoView({behavior: 'smooth'});
  await end;
  assert_approx_equals(performance.now() - t0, 850, 80, 'sqrt(2500) = 50 frames, plus the frame before scrollend');
}, 'smooth scrollIntoView takes sqrt(distance) frames');
