// Port of the essentials of WPT css/cssom-view/element-scroll-methods.html and scrollTop-*.html (CSSOM View §6.4):
// scroll(), scrollTo(), scrollBy(), scrollTop and scrollLeft of scroll containers.
function makeDoc(t, html, {quirks = false, width = 300, height = 200} = {}) {
  // document.write into the initial about:blank document of an iframe: no doctype gives quirks mode.
  const f = document.createElement('iframe');
  f.setAttribute('width', width);
  f.setAttribute('height', height);
  f.style.cssText = 'border:0;display:block';
  t.add_cleanup(() => f.remove());
  document.body.appendChild(f);
  const d = f.contentDocument;
  d.open();
  d.write((quirks ? '' : '<!doctype html>') + '<style>html,body{margin:0}</style>' + html);
  d.close();
  return Promise.resolve(d);
}
const $ = (d, id) => d.getElementById(id);
const rect = (r) => [r.x, r.y, r.width, r.height];

const box = '<div id=s style="width:100px;height:100px;overflow:scroll"><div style="width:400px;height:500px"></div></div>';

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  assert_equals(s.scrollTop, 0);
  assert_equals(s.scrollLeft, 0);
  s.scrollTop = 120;
  s.scrollLeft = 30;
  assert_equals(s.scrollTop, 120);
  assert_equals(s.scrollLeft, 30);
  s.scrollTop = 100000;
  assert_equals(s.scrollTop, 400, 'clamped to scrollHeight - clientHeight');
  s.scrollLeft = -50;
  assert_equals(s.scrollLeft, 0, 'clamped to 0');
}, 'scrollTop and scrollLeft clamp');

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  s.scrollTop = 10.5;
  s.scrollLeft = 7.25;
  assert_equals(s.scrollTop, 11, 'offsets land on whole pixels');
  assert_equals(s.scrollLeft, 7);
}, 'fractional offsets are snapped to the pixel grid');

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  const p = s.scrollTo(20, 40);
  assert_true(p instanceof d.defaultView.Promise, 'scroll methods return a promise');
  assert_equals(s.scrollLeft, 20);
  assert_equals(s.scrollTop, 40);
  s.scroll({left: 5});
  assert_equals(s.scrollLeft, 5);
  assert_equals(s.scrollTop, 40, 'an absent coordinate keeps its value');
  s.scrollTo({top: 70, behavior: 'instant'});
  assert_equals(s.scrollTop, 70);
  s.scroll(1, 2);
  assert_array_equals([s.scrollLeft, s.scrollTop], [1, 2]);
  assert_object_equals(await s.scrollTo(0, 0), {interrupted: false});
}, 'scroll() and scrollTo()');

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  s.scrollTo(10, 10);
  s.scrollBy(5, 15);
  assert_array_equals([s.scrollLeft, s.scrollTop], [15, 25]);
  s.scrollBy({left: -20, top: 0});
  assert_array_equals([s.scrollLeft, s.scrollTop], [0, 25]);
  s.scrollBy({top: 1});
  assert_equals(s.scrollTop, 26);
}, 'scrollBy()');

promise_test(async (t) => {
  const d = await makeDoc(t, box);
  const s = $(d, 's');
  s.scrollTo(20, 30);
  s.scrollTo(NaN, Infinity);
  assert_array_equals([s.scrollLeft, s.scrollTop], [0, 0], 'non-finite values are 0');
  s.scrollTo({left: -Infinity});
  assert_equals(s.scrollLeft, 0);
  s.scrollTop = NaN;
  assert_equals(s.scrollTop, 0);
  s.scrollTop = '15';
  assert_equals(s.scrollTop, 15, 'converted to a number');
}, 'non-finite coordinates');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:100px;height:100px;overflow:hidden"><div style="height:300px"></div></div><div id=b style="width:100px;height:50px"></div>');
  const a = $(d, 'a'), b = $(d, 'b');
  a.scrollTop = 40;
  assert_equals(a.scrollTop, 40, 'script can scroll overflow: hidden');
  b.scrollTop = 10;
  assert_equals(b.scrollTop, 0, 'a box that cannot scroll');
  b.scrollTo(10, 10);
  assert_equals(b.scrollLeft, 0);
}, 'overflow: hidden scrolls by script, a box without scrolling does not');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:600px;height:900px"></div>');
  const r = d.documentElement;
  r.scrollTop = 250;
  assert_equals(d.defaultView.scrollY, 250);
  assert_equals(r.scrollTop, 250);
  r.scrollTo(100, 0);
  assert_equals(d.defaultView.scrollX, 100);
  r.scrollBy(10, 10);
  assert_array_equals([d.defaultView.scrollX, d.defaultView.scrollY], [110, 10]);
  r.scrollTop = 100000;
  assert_equals(r.scrollTop, 700, 'document height minus the viewport');
}, 'the root element scrolls the viewport in standards mode');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:scroll"><div style="height:300px"></div></div>');
  const s = $(d, 's');
  let events = 0;
  s.addEventListener('scroll', () => events++);
  s.scrollTop = 30;
  s.scrollTop = 30;
  await new Promise((resolve) => d.defaultView.requestAnimationFrame(() => d.defaultView.requestAnimationFrame(resolve)));
  assert_equals(events, 1, 'one scroll event for the frame, none for a scroll that changed nothing');
}, 'scroll events');
