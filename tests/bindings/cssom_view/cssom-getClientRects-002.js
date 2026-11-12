// Port of the essentials of WPT css/cssom-view/cssom-getClientRects-002.html and getClientRects-*.html (CSSOM View
// §6.4): one rect per border box, one per line box of an inline.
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
  const d = await makeDoc(t, '<div id=a style="width:100px;height:40px;border:2px solid"></div>');
  const rs = $(d, 'a').getClientRects();
  assert_equals(rs.length, 1);
  assert_true(rs instanceof d.defaultView.DOMRectList);
  assert_array_equals(rect(rs[0]), [0, 0, 104, 44]);
  assert_equals(rs.item(0), rs[0]);
  assert_equals(rs.item(1), null);
  assert_equals(rs[1], undefined);
}, 'a block has one border box');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:60px;font:16px/20px monospace;color:red">xx <span id=s>yy zz ww vv</span> end</div>');
  const rs = $(d, 's').getClientRects();
  assert_greater_than(rs.length, 1);
  for (let i = 1; i < rs.length; i++) assert_greater_than(rs[i].top, rs[i - 1].top, 'rects follow the lines');
  assert_equals(rs[0].height, rs[1].height);
}, 'a wrapping inline has a rect per line');

promise_test(async (t) => {
  const d = await makeDoc(t, '<table id=t style="border-collapse:separate;border-spacing:0"><tr id=r><td id=c style="width:60px;height:20px;padding:0">x</td></tr></table>');
  assert_equals($(d, 't').getClientRects().length, 1);
  assert_equals($(d, 'r').getClientRects().length, 1);
  assert_equals($(d, 'c').getClientRects()[0].width, 60);
}, 'table parts have rects');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:100px;height:20px;transform:rotate(45deg)"></div>');
  const rs = $(d, 'a').getClientRects();
  assert_equals(rs.length, 1);
  assert_approx_equals(rs[0].width, 84.85, 0.01, 'the bounding box of the rotated quad');
  assert_approx_equals(rs[0].height, 84.85, 0.01);
}, 'client rects are the bounding boxes of transformed quads');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="visibility:hidden;width:10px;height:10px"></div><div id=b style="opacity:0;width:10px;height:10px"></div><div id=c style="position:fixed;left:5px;top:6px;width:7px;height:8px"></div>');
  assert_equals($(d, 'a').getClientRects().length, 1, 'visibility: hidden keeps its box');
  assert_equals($(d, 'b').getClientRects().length, 1);
  d.defaultView.scrollTo(0, 100);
  assert_array_equals(rect($(d, 'c').getBoundingClientRect()), [5, 6, 7, 8], 'fixed boxes ignore the scroll');
}, 'hidden boxes still have rects, fixed boxes do not scroll');
