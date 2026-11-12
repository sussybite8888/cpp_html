// CSS Scroll Anchoring 1: the anchor node of a scroller keeps its place when content before it changes (§2.2-§2.4), unless
// overflow-anchor: none excludes it or a suppression trigger (§2.3) fires. The adjustment is applied by the next rendering update.
function makeDoc(t, html, {width = 300, height = 300} = {}) {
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
const column = (n, extra = '') => `<div id=top></div>${Array.from({length: n}, (_, i) => `<div class=k id=k${i} ${extra}></div>`).join('')}`;

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 600, 'the content moved down by 100: the scroller follows');
  $(d, 'top').style.height = '30px';
  await frames(d, 3);
  assert_equals(w.scrollY, 530, 'and back up');
}, 'content inserted above the anchor moves the viewport');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  const fresh = d.createElement('div');
  fresh.style.height = '250px';
  w.scrollTo(0, 500);
  d.body.insertBefore(fresh, $(d, 'k0'));
  await frames(d, 3);
  assert_equals(w.scrollY, 750);
  fresh.remove();
  await frames(d, 3);
  assert_equals(w.scrollY, 500);
}, 'inserting and removing elements before the anchor');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 0, 'at the scroll origin nothing is anchored');
}, 'no anchoring at the scroll origin');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  $(d, 'k5').style.overflowAnchor = 'none';  // the first candidate is excluded; the next block anchors
  await frame(d);
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 600);
}, 'overflow-anchor: none on one candidate selects another');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  d.documentElement.style.overflowAnchor = 'none';
  await frame(d);
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 500, 'nothing may anchor, the content shifts under the viewport');
}, 'overflow-anchor: none on the root disables viewport anchoring');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  w.scrollTo(0, 500);
  $(d, 'k5').style.marginTop = '7px';  // a change of the anchor's own offset properties is a suppression trigger
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 500, 'suppressed: the page asked for this shift');
  $(d, 'top').style.height = '150px';
  await frames(d, 3);
  assert_equals(w.scrollY, 550, 'a new anchor is chosen and anchoring works again');
}, 'a change of the anchor\'s margin suppresses the adjustment once');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  w.scrollTo(0, 500);
  d.body.style.paddingTop = '40px';  // an ancestor of the anchor
  await frames(d, 3);
  assert_equals(w.scrollY, 500);
}, 'a change of an ancestor\'s padding is a suppression trigger');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  w.scrollTo(0, 500);
  $(d, 'k5').style.transform = 'translateY(5px)';
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 500, 'transform is a trigger too');
}, 'a transform change on the anchor suppresses the adjustment');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:200px;height:200px;overflow:auto"><div id=top></div>' + Array.from({length: 8}, () => '<div class=k></div>').join('') + '</div>');
  const s = $(d, 's');
  s.scrollTop = 250;
  $(d, 'top').style.height = '60px';
  await frames(d, 3);
  assert_equals(s.scrollTop, 310);
  assert_equals(d.defaultView.scrollY, 0);
}, 'element scrollers anchor too');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  w.scrollTo(0, 500);
  $(d, 'k5').remove();  // the anchor itself leaves
  await frames(d, 3);
  assert_equals(w.scrollY, 500);
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 600, 'another node anchors afterwards');
}, 'removing the anchor chooses a new one');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=fixedbar style="position:fixed;top:0;height:50px;width:100px"></div>' + column(30));
  const w = d.defaultView;
  w.scrollTo(0, 500);
  $(d, 'fixedbar').style.height = '80px';  // fixed boxes do not scroll with the document: never the anchor
  await frames(d, 3);
  assert_equals(w.scrollY, 500);
}, 'fixed boxes are not anchors');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  let events = 0;
  d.addEventListener('scroll', () => events++);
  w.scrollTo(0, 500);
  await frames(d, 2);
  const before = events;
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(events, before + 1, 'the adjustment is a scroll and fires a scroll event');
}, 'an anchoring adjustment fires a scroll event');

promise_test(async (t) => {
  const d = await makeDoc(t, column(30));
  const w = d.defaultView;
  w.scrollTo(0, 500);
  await frames(d, 2);
  $(d, 'k5').style.overflowAnchor = 'none';  // set after the anchor was chosen: Chrome keeps it
  $(d, 'top').style.height = '100px';
  await frames(d, 3);
  assert_equals(w.scrollY, 600);
}, 'overflow-anchor: none only decides who can be chosen');
