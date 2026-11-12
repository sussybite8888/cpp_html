// Port of the essentials of WPT css/cssom-view/cssom-getBoundingClientRect-001.html and getBoundingClientRect-*.html
// (CSSOM View §6.4): the union of the client rects, relative to the viewport, with transforms and scrolling applied.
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
  const d = await makeDoc(t, '<div id=a style="margin:10px 20px;width:100px;height:50px"></div>');
  const r = $(d, 'a').getBoundingClientRect();
  assert_array_equals(rect(r), [20, 10, 100, 50]);
  assert_equals(r.left, 20); assert_equals(r.top, 10); assert_equals(r.right, 120); assert_equals(r.bottom, 60);
  assert_true(r instanceof d.defaultView.DOMRect);
}, 'a block box');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="margin-left:10.5px;margin-top:3.25px;width:50.6px;height:20.7px"></div>');
  const r = $(d, 'a').getBoundingClientRect();
  assert_approx_equals(r.x, 10.5, 1 / 64);
  assert_approx_equals(r.y, 3.25, 1 / 64);
  assert_approx_equals(r.width, 50.6, 1 / 64);
  assert_approx_equals(r.height, 20.7, 1 / 64);
}, 'fractional layout is not snapped');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:100px;height:50px;transform:translate(10px,20px)"></div>' +
    '<div id=b style="margin-top:100px;width:100px;height:50px;transform:rotate(90deg)"></div>' +
    '<div id=c style="margin-top:100px;width:100px;height:50px;transform:scale(2);transform-origin:0 0"></div>');
  assert_array_equals(rect($(d, 'a').getBoundingClientRect()), [10, 20, 100, 50]);
  const b = $(d, 'b').getBoundingClientRect();
  // Rotated about the centre (50, 25) of the box at y=150..200: the bounding box is 50 wide and 100 tall.
  assert_approx_equals(b.width, 50, 0.01);
  assert_approx_equals(b.height, 100, 0.01);
  assert_approx_equals(b.x, 25, 0.01);
  assert_approx_equals(b.y, 150 + 25 - 50, 0.01);
  assert_array_equals(rect($(d, 'c').getBoundingClientRect()).map(Math.round), [0, 300, 200, 100]);
}, 'transforms are applied to the box');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto"><div id=a style="margin-top:30px;height:20px;width:40px"></div><div style="height:500px"></div></div>');
  const s = $(d, 's'), a = $(d, 'a');
  assert_equals(a.getBoundingClientRect().y, 30);
  s.scrollTop = 10;
  assert_equals(a.getBoundingClientRect().y, 20, 'scrolling moves the box');
  d.defaultView.scrollTo(0, 0);
}, 'scroll offsets of ancestors count');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="height:1000px"></div><div id=a style="height:20px;width:30px"></div>');
  const a = $(d, 'a');
  assert_equals(a.getBoundingClientRect().y, 1000);
  d.defaultView.scrollTo(0, 400);
  assert_equals(a.getBoundingClientRect().y, 600, 'relative to the viewport, not the document');
  d.defaultView.scrollTo(0, 0);
}, 'the viewport scroll offset is subtracted');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=n style="display:none"></div><div id=c style="display:contents"><span id=k>x</span></div>');
  assert_array_equals(rect($(d, 'n').getBoundingClientRect()), [0, 0, 0, 0]);
  assert_array_equals(rect($(d, 'c').getBoundingClientRect()), [0, 0, 0, 0], 'display: contents has no box');
  assert_equals($(d, 'n').getClientRects().length, 0);
  const e = d.createElement('div');
  assert_array_equals(rect(e.getBoundingClientRect()), [0, 0, 0, 0], 'disconnected');
}, 'elements without a box give the empty rect');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:100px;font:20px/20px monospace"><span id=s>aaa bbb ccc ddd eee</span></div><span id=e></span>');
  const s = $(d, 's');
  const rects = s.getClientRects();
  assert_greater_than(rects.length, 1, 'an inline box that wraps has a rect per line');
  const b = s.getBoundingClientRect();
  let top = Infinity, bottom = -Infinity;
  for (const r of rects) { top = Math.min(top, r.top); bottom = Math.max(bottom, r.bottom); }
  assert_equals(b.top, top);
  assert_equals(b.bottom, bottom);
  assert_equals($(d, 'e').getBoundingClientRect().width, 0);
}, 'the bounding rect of an inline box spans its line boxes');
