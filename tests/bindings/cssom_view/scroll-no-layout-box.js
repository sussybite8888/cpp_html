// Port of the essentials of WPT css/cssom-view/scroll-no-layout-box.html (CSSOM View §6.4): elements without a box
// ignore the scroll methods and report 0 for every geometry member.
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
  const d = await makeDoc(t, '<div id=n style="display:none;width:100px;height:100px;overflow:scroll"><div style="height:500px"></div></div><div id=c style="display:contents"></div>');
  for (const id of ['n', 'c']) {
    const e = $(d, id);
    e.scrollTop = 30;
    e.scrollTo(5, 5);
    e.scrollBy(1, 1);
    assert_equals(e.scrollTop, 0, id);
    assert_equals(e.scrollLeft, 0, id);
    assert_equals(e.scrollWidth, 0, id);
    assert_equals(e.scrollHeight, 0, id);
    assert_equals(e.clientWidth, 0, id);
    assert_equals(e.clientHeight, 0, id);
    assert_equals(e.clientTop, 0, id);
    assert_equals(e.clientLeft, 0, id);
    assert_equals(e.offsetWidth, 0, id);
    assert_equals(e.offsetHeight, 0, id);
    assert_equals(e.offsetTop, 0, id);
    assert_equals(e.offsetLeft, 0, id);
    assert_equals(e.offsetParent, null, id);
  }
}, 'no box: everything is 0');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=n style="display:none;overflow:scroll;width:100px;height:100px"><div style="height:500px"></div></div>');
  const n = $(d, 'n');
  n.style.display = 'block';
  assert_equals(n.scrollTop, 0, 'a box that appears starts unscrolled');
  n.scrollTop = 50;
  assert_equals(n.scrollTop, 50);
}, 'a box that appears later scrolls normally');

promise_test(async (t) => {
  const e = document.createElement('div');
  e.scrollTop = 10;
  assert_equals(e.scrollTop, 0);
  assert_equals(e.clientWidth, 0);
  assert_equals(e.offsetParent, null);
  assert_equals(e.getClientRects().length, 0);
}, 'a disconnected element');
