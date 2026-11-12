// Hostile and odd input must never crash or hang: non-finite and huge values, detached and box-less elements, deep scroller
// nesting, scrollers removed or frames destroyed while animating, thousands of snap areas.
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
const tall = '<div style="height:3000px;width:100px"></div>';

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  for (const v of [NaN, Infinity, -Infinity, 1e300, -1e300, '12abc', null, undefined, {}, [], 2 ** 53]) {
    for (const behavior of ['instant', 'smooth', 'auto']) {
      try { w.scrollTo({top: v, left: v, behavior}); } catch (e) {}
      try { w.scrollBy({top: v, left: v, behavior}); } catch (e) {}
    }
    await frames(d, 2);
  }
  await frames(d, 60);
  assert_true(w.scrollY >= 0 && w.scrollY <= 2800, 'ended inside the range, at ' + w.scrollY);
  assert_true(w.scrollX >= 0 && w.scrollX <= 0);
}, 'non-finite, huge and odd scroll arguments');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto"><div style="height:1000px"></div></div>');
  const s = $(d, 's');
  for (const v of [NaN, Infinity, -1e30, 1e30, 'abc', 0.5, -0.5]) {
    try { s.scrollTop = v; s.scrollLeft = v; } catch (e) {}
    try { s.scrollTo(v, v); s.scrollBy(v, v); } catch (e) {}
    assert_true(Number.isFinite(s.scrollTop) && s.scrollTop >= 0 && s.scrollTop <= 900, 'scrollTop ' + s.scrollTop);
  }
}, 'element scroll members with odd values');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=z style="width:0;height:0;overflow:auto;scroll-snap-type:both mandatory"><div style="height:50px;scroll-snap-align:start"></div></div>');
  const z = $(d, 'z');
  z.scrollTo({top: 20, behavior: 'smooth'});
  z.scrollIntoView({behavior: 'smooth'});
  await frames(d, 5);
  assert_true(z.scrollTop >= 0 && z.scrollTop <= 50, 'inside the 50px of overflow, at ' + z.scrollTop);
}, 'zero-size snap containers');

promise_test(async (t) => {
  let html = '<div id=inner style="height:50px"></div>';
  for (let i = 0; i < 60; i++) html = `<div style="width:${300 - i}px;height:${180 - i}px;overflow:auto;scroll-behavior:smooth"><div style="height:${40}px"></div>${html}<div style="height:400px"></div></div>`;
  const d = await makeDoc(t, html);
  $(d, 'inner').scrollIntoView({behavior: 'smooth', block: 'center'});
  await frames(d, 60);
  assert_true(true);
}, 'sixty nested scrollers scrolled into view smoothly');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  w.scrollTo({top: 2000, behavior: 'smooth'});
  await frames(d, 4);
  d.open();  // the document is replaced under the animation
  d.write('<!doctype html><div style="height:100px">x</div>');
  d.close();
  await frames(d, 5);
  w.scrollTo({top: 10, behavior: 'smooth'});
  await frames(d, 5);
  assert_equals(w.scrollY, 0);
}, 'the document is replaced while its scroll animates');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto"><div style="height:1000px"></div></div>');
  const s = $(d, 's');
  s.scrollTo({top: 500, behavior: 'smooth'});
  await frames(d, 2);
  s.style.display = 'none';  // loses its box mid-animation
  await frames(d, 4);
  s.style.display = 'block';
  await frames(d, 4);
  s.scrollTo({top: 50, behavior: 'instant'});
  assert_equals(s.scrollTop, 50);
}, 'a scroller that loses and regains its box mid-animation');

promise_test(async (t) => {
  let areas = '';
  for (let i = 0; i < 3000; i++) areas += '<div></div>';
  const d = await makeDoc(t, `<style>#s{width:300px;height:200px;overflow:auto;scroll-snap-type:y mandatory} #s div{height:20px;scroll-snap-align:start}</style><div id=s>${areas}</div>`);
  const s = $(d, 's');
  s.scrollTop = 33333;
  assert_equals(s.scrollTop % 20, 0, 'snapped, at ' + s.scrollTop);
  s.scrollTo({top: 100, behavior: 'smooth'});
  await frames(d, 120);
  assert_equals(s.scrollTop, 100);
}, 'thousands of snap areas');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  const events = [];
  d.addEventListener('scroll', () => { events.push('scroll'); w.scrollBy(0, 1); });
  d.addEventListener('scrollend', () => events.push('scrollend'));
  w.scrollTo(0, 10);
  await frames(d, 6);
  assert_true(events.filter((e) => e == 'scroll').length >= 3, 'a handler that scrolls again keeps getting events, one per frame');
  assert_true(w.scrollY >= 13);
}, 'a scroll handler that scrolls again does not loop within a frame');
