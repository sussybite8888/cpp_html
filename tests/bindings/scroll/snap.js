// CSS Scroll Snap 1: snap positions for programmatic scrolls (§6.1), mandatory and proximity (§6.2), scroll-padding and
// scroll-margin (§3-§4), alignments in the container's writing mode, areas taller than the snapport (§6.3 covering), the
// viewport taking the root element's scroll-snap-type, and re-snapping after layout.
function makeDoc(t, html, {width = 300, height = 300} = {}) {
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

const pages = (type, extra = '') => `<style>#s{width:300px;height:300px;overflow:auto;scroll-snap-type:${type}} #s div{height:300px;scroll-snap-align:start}${extra}</style>
  <div id=s><div id=a></div><div id=b></div><div id=c></div><div id=e></div></div>`;

promise_test(async (t) => {
  const d = await makeDoc(t, pages('y mandatory'));
  const s = $(d, 's');
  s.scrollTo(0, 140);
  assert_equals(s.scrollTop, 0, '140 is closer to the first page');
  s.scrollTo(0, 160);
  assert_equals(s.scrollTop, 300, '160 is closer to the second');
  s.scrollBy(0, 400);
  assert_equals(s.scrollTop, 600);
  s.scrollTop = 880;
  assert_equals(s.scrollTop, 900, 'the scrollTop setter snaps too');
  s.scrollTop = 1e6;
  assert_equals(s.scrollTop, 900);
}, 'mandatory snapping moves programmatic scrolls to the closest position');

promise_test(async (t) => {
  const d = await makeDoc(t, pages('y proximity'));
  const s = $(d, 's');
  s.scrollTop = 80;
  assert_equals(s.scrollTop, 0, 'within a third of the snapport of a position: snaps');
  s.scrollTop = 140;
  assert_equals(s.scrollTop, 140, 'farther than that from every position: stays');
  s.scrollTop = 380;
  assert_equals(s.scrollTop, 300);
}, 'proximity snapping only snaps when close');

promise_test(async (t) => {
  const d = await makeDoc(t, pages('y mandatory'));
  const s = $(d, 's');
  s.scrollLeft = 5;
  assert_equals(s.scrollLeft, 0, 'no horizontal overflow, nothing happens');
  s.style.scrollSnapType = 'none';
  s.scrollTop = 140;
  assert_equals(s.scrollTop, 140, 'snapping stopped with scroll-snap-type: none');
}, 'scroll-snap-type: none turns snapping off');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#s{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory;scroll-padding-top:50px}
    #s div{height:200px;scroll-snap-align:start} #b{scroll-margin-top:10px}</style>
    <div id=s><div id=a></div><div id=b></div><div id=c></div><div id=e></div></div>`);
  const s = $(d, 's');
  s.scrollTop = 150;
  assert_equals(s.scrollTop, 140, 'b: 200 - 10 (margin) - 50 (padding)');
  s.scrollTop = 330;
  assert_equals(s.scrollTop, 350, 'c: 400 - 50');
}, 'scroll-padding and scroll-margin move the snap positions');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#s{width:300px;height:100px;overflow:auto;scroll-snap-type:x mandatory;white-space:nowrap}
    #s div{display:inline-block;width:200px;height:50px} .c{scroll-snap-align:center} .e{scroll-snap-align:end}</style>
    <div id=s><div class=c></div><div class=c></div><div class=e></div><div class=c></div></div>`);
  const s = $(d, 's');
  s.scrollLeft = 60;
  assert_equals(s.scrollLeft, 0, 'the first centred item cannot centre: clamped to the start');
  s.scrollLeft = 200;
  assert_equals(s.scrollLeft, 150, 'the second centred: 300 - 150');
  s.scrollLeft = 400;
  assert_equals(s.scrollLeft, 300, 'the end-aligned third: its right edge (600) at the right edge (300)');
}, 'center and end alignments on the inline axis');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#s{width:300px;height:100px;overflow:auto;scroll-snap-type:x mandatory;direction:rtl;white-space:nowrap}
    #s div{display:inline-block;width:300px;height:50px;scroll-snap-align:start}</style>
    <div id=s><div></div><div></div><div></div></div>`);
  const s = $(d, 's');
  assert_equals(s.scrollLeft, 0, 'rtl starts at its right end');
  s.scrollLeft = -140;
  assert_equals(s.scrollLeft, 0);
  s.scrollLeft = -160;
  assert_equals(s.scrollLeft, -300, 'inline start is the right edge');
}, 'start alignment follows the container\'s direction');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#s{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory}
    #s div{scroll-snap-align:start} #tall{height:1000px} #next{height:300px}</style>
    <div id=s><div id=tall></div><div id=next></div></div>`);
  const s = $(d, 's');
  s.scrollTop = 400;
  assert_equals(s.scrollTop, 400, 'inside the range that keeps the snapport covered by the tall area');
  s.scrollTop = 690;
  assert_equals(s.scrollTop, 690, 'still in that range');
  s.scrollTop = 750;
  assert_equals(s.scrollTop, 700, 'the end of that range is closer than the next area');
  s.scrollTop = 900;
  assert_equals(s.scrollTop, 1000, 'closer to the next area');
}, 'an area taller than the snapport is a range of snap positions');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>html{scroll-snap-type:y mandatory} section{height:300px;scroll-snap-align:start}</style>
    <section></section><section></section><section></section>`);
  const w = d.defaultView;
  w.scrollTo(0, 200);
  assert_equals(w.scrollY, 300, 'the root element\'s type applies to the viewport');
  w.scrollTo(0, 440);
  assert_equals(w.scrollY, 300);
}, 'the viewport snaps by the root element\'s scroll-snap-type');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>body{scroll-snap-type:y mandatory} section{height:300px;scroll-snap-align:start}</style>
    <section></section><section></section><section></section>`);
  const w = d.defaultView;
  w.scrollTo(0, 200);
  assert_equals(w.scrollY, 200, 'the body\'s scroll-snap-type is not propagated');
}, 'only the root element\'s scroll-snap-type reaches the viewport');

promise_test(async (t) => {
  const d = await makeDoc(t, pages('y mandatory'));
  const s = $(d, 's');
  s.scrollTop = 300;
  assert_equals(s.scrollTop, 300);
  $(d, 'a').style.height = '100px';  // b now starts at 100
  await frames(d, 3);
  assert_equals(s.scrollTop, 100, 'the container follows the area it was snapped to');
  $(d, 'a').style.height = '500px';
  await frames(d, 3);
  assert_equals(s.scrollTop, 500);
}, 're-snapping after layout keeps the snapped element in place');

promise_test(async (t) => {
  const d = await makeDoc(t, pages('y mandatory').replace('<div id=a>', '<div id=a style="margin-top:120px">'));
  const s = $(d, 's');
  await frame(d);
  assert_equals(s.scrollTop, 120, 'the first layout puts the container on a snap position');
}, 'a container is snapped when first laid out');

promise_test(async (t) => {
  const d = await makeDoc(t, pages('y mandatory'));
  const s = $(d, 's');
  const ends = [];
  s.addEventListener('scrollend', () => ends.push(s.scrollTop));
  s.scrollTop = 170;
  await frames(d, 3);
  assert_array_equals(ends, [300], 'scrollend reports the snapped position');
}, 'scroll events report the snapped offset');

promise_test(async (t) => {
  const d = await makeDoc(t, `<style>#o{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory}
    #i{height:300px;overflow:auto;scroll-snap-type:y mandatory;scroll-snap-align:start} .p{height:200px;scroll-snap-align:start}</style>
    <div id=o><div id=i><div class=p></div><div class=p></div><div class=p></div></div><div style="height:300px"></div></div>`);
  $(d, 'i').scrollTop = 130;
  assert_equals($(d, 'i').scrollTop, 200, 'the inner container snaps to its own areas');
  $(d, 'o').scrollTop = 160;
  assert_equals($(d, 'o').scrollTop, 0, 'the outer one only has the inner box itself');
}, 'nested snap containers each have their own areas');
