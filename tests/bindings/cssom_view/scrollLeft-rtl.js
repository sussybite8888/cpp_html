// Port of the essentials of WPT css/cssom-view/scrollLeft-rtl*.html and scroll-origin-writing-mode.html (CSSOM View
// §6.4): scroll offsets of right-to-left and vertical scroll containers start at the origin of their writing mode and
// run to negative offsets.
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


promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s dir=rtl style="width:100px;height:60px;overflow:scroll"><div style="width:300px;height:30px"></div></div>');
  const s = $(d, 's');
  assert_equals(s.scrollLeft, 0, 'starts at the right edge');
  s.scrollLeft = -50;
  assert_equals(s.scrollLeft, -50);
  s.scrollLeft = 80;
  assert_equals(s.scrollLeft, 0, 'positive offsets clamp to 0');
  s.scrollLeft = -100000;
  assert_equals(s.scrollLeft, -200, 'the far end: -(scrollWidth - clientWidth)');
  s.scrollBy(30, 0);
  assert_equals(s.scrollLeft, -170);
  assert_equals(s.scrollWidth, 300);
}, 'direction: rtl');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="writing-mode:vertical-rl;width:100px;height:60px;overflow:scroll"><div style="width:300px;height:30px"></div></div>');
  const s = $(d, 's');
  assert_equals(s.scrollLeft, 0);
  assert_equals(s.scrollTop, 0);
  s.scrollLeft = -120;
  assert_equals(s.scrollLeft, -120);
  s.scrollTop = 10;
  assert_equals(s.scrollTop, 0, 'nothing to scroll vertically');
  s.scrollLeft = -1000;
  assert_equals(s.scrollLeft, -200);
}, 'writing-mode: vertical-rl');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="writing-mode:vertical-lr;width:100px;height:60px;overflow:scroll"><div style="width:300px;height:30px"></div></div>');
  const s = $(d, 's');
  s.scrollLeft = 120;
  assert_equals(s.scrollLeft, 120, 'vertical-lr scrolls to the right');
  s.scrollLeft = -5;
  assert_equals(s.scrollLeft, 0);
}, 'writing-mode: vertical-lr');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s dir=rtl style="width:100px;height:60px;overflow:hidden"><div style="width:300px;height:30px;margin-right:-200px"></div></div><div id=o style="width:100px;height:50px;overflow:auto;position:relative"><div style="position:absolute;left:-40px;top:-30px;width:10px;height:10px"></div><div style="height:200px;width:50px"></div></div>');
  const o = $(d, 'o');
  o.scrollLeft = -20;
  o.scrollTop = -20;
  assert_equals(o.scrollLeft, 0, 'overflow before the origin cannot be reached in ltr');
  assert_equals(o.scrollTop, 0);
}, 'overflow before the scroll origin is unreachable');
