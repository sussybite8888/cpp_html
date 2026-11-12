// scroll and scrollend events (CSSOM View §13.2 "run the scroll steps", Chrome's scrollend): queued per scroller, fired in
// "update the rendering" once per frame in order scroll then scrollend; the document's bubble to the window, an element's do not.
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
const box = '<div id=s style="width:100px;height:100px;overflow:auto"><div style="height:1000px"></div></div>';

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  const log = [];
  w.addEventListener('scroll', (e) => log.push(['window scroll', e.target === d, e.bubbles, e.cancelable]));
  w.addEventListener('scrollend', (e) => log.push(['window scrollend', e.target === d, e.bubbles]));
  d.addEventListener('scroll', () => log.push(['document scroll']));
  w.scrollTo(0, 10);
  w.scrollTo(0, 20);
  w.scrollTo(0, 30);
  assert_equals(log.length, 0, 'events wait for the rendering update');
  await frames(d, 2);
  assert_array_equals(log.map((e) => e[0]), ['document scroll', 'window scroll', 'window scrollend'], 'one of each, scroll first');
  assert_array_equals(log[1].slice(1), [true, true, false], 'target the document, bubbles, not cancelable');
  assert_array_equals(log[2].slice(1), [true, true], 'scrollend: the document, bubbling');
}, 'document scroll events bubble to the window; several scrolls in a frame fire once');

promise_test(async (t) => {
  const d = await makeDoc(t, box + tall);
  const s = $(d, 's');
  const log = [];
  s.addEventListener('scroll', (e) => log.push(['s scroll', e.bubbles]));
  s.addEventListener('scrollend', (e) => log.push(['s scrollend', e.bubbles]));
  d.addEventListener('scroll', () => log.push(['document']));
  d.addEventListener('scrollend', () => log.push(['document end']));
  d.defaultView.addEventListener('scroll', () => log.push(['window']));
  s.scrollTop = 50;
  await frames(d, 2);
  assert_equals(JSON.stringify(log), JSON.stringify([['s scroll', false], ['s scrollend', false]]), 'nothing reaches the document');
}, 'an element\'s scroll events do not bubble');

promise_test(async (t) => {
  const d = await makeDoc(t, box + tall);
  const s = $(d, 's');
  let n = 0;
  s.onscroll = () => n++;
  let m = 0;
  s.onscrollend = () => m++;
  s.scrollTop = 20;
  await frames(d, 2);
  assert_equals(n, 1);
  assert_equals(m, 1);
  s.scrollTop = 20;  // same offset: no event
  await frames(d, 2);
  assert_equals(n, 1);
  assert_equals(m, 1);
  s.scrollTop = 21;
  await frames(d, 2);
  assert_equals(n, 2);
  assert_equals(m, 2);
}, 'onscroll and onscrollend handlers; no event without movement');

promise_test(async (t) => {
  const d = await makeDoc(t, tall);
  const w = d.defaultView;
  let n = 0;
  d.addEventListener('scroll', () => n++);
  for (let i = 1; i <= 5; i++) {
    w.scrollTo(0, i * 10);
    await frame(d);
  }
  await frames(d, 2);
  assert_equals(n, 5, 'a scroll in each of five frames fires five events');
}, 'one scroll event per frame');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto"><div style="height:1000px"></div></div><div id=u style="width:100px;height:100px;overflow:auto"><div style="height:1000px"></div></div>');
  const log = [];
  $(d, 's').addEventListener('scroll', () => log.push('s'));
  $(d, 'u').addEventListener('scroll', () => log.push('u'));
  $(d, 'u').scrollTop = 5;
  $(d, 's').scrollTop = 5;
  await frames(d, 2);
  assert_array_equals(log, ['u', 's'], 'in the order the scrolls happened');
}, 'scroll targets fire in the order they were queued');

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  let n = 0;
  s.addEventListener('scroll', () => {
    n++;
    if (n < 3) s.scrollTop += 10;  // scrolling from the handler queues the next frame's event
  });
  s.scrollTop = 10;
  await frames(d, 1);
  assert_equals(n, 1);
  await frames(d, 4);
  assert_equals(n, 3);
  assert_equals(s.scrollTop, 30);
}, 'a scroll made by a handler is reported in the next frame');

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  s.addEventListener('scroll', () => s.remove());
  s.scrollTop = 10;
  await frames(d, 3);
  assert_false(s.isConnected);
}, 'a handler that removes its target is harmless');

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  let n = 0;
  s.addEventListener('scroll', () => n++);
  s.scrollTop = 10;
  s.remove();  // before the event is due
  await frames(d, 3);
  assert_equals(n, 1, 'the event is still delivered: the target exists even though it left the tree');
}, 'a scroll event queued for an element that was removed is still delivered');
