// Port of the essentials of WPT css/cssom-view/rangeGetClientRects-*.html (CSSOM View §6.5, Range.getClientRects() and
// getBoundingClientRect()): the border boxes of the elements the range selects and the rects of its text.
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


const html = '<div id=p style="width:300px;font:20px/20px monospace"><span id=a>hello</span> <b id=b style="display:inline-block;width:40px;height:20px;background:red"></b> <i id=c>world</i></div>';

promise_test(async (t) => {
  const d = await makeDoc(t, html);
  const r = d.createRange();
  r.selectNodeContents($(d, 'p'));
  const rs = r.getClientRects();
  assert_true(rs.length >= 5, 'the spans and their text, the box and the white space');
  const b = r.getBoundingClientRect();
  const p = $(d, 'p').getBoundingClientRect();
  assert_approx_equals(b.left, p.left, 1);
  assert_approx_equals(b.top, p.top, 5, 'the text boxes may stick out of the line box');
  assert_greater_than(b.height, 15);
  assert_true(r instanceof d.defaultView.Range);
}, 'the contents of a block');

promise_test(async (t) => {
  const d = await makeDoc(t, html);
  const r = d.createRange();
  const text = $(d, 'a').firstChild;
  r.setStart(text, 1);
  r.setEnd(text, 3);
  const rs = r.getClientRects();
  assert_equals(rs.length, 1);
  // monospace at 20px: every character is the same advance; two of them
  const one = (() => { const q = d.createRange(); q.setStart(text, 0); q.setEnd(text, 1); return q.getBoundingClientRect().width; })();
  assert_approx_equals(rs[0].width, 2 * one, 0.1);
  assert_approx_equals(rs[0].left, $(d, 'a').getBoundingClientRect().left + one, 0.1);
  assert_equals(rs[0].height, $(d, 'a').getBoundingClientRect().height);
}, 'part of a text node');

promise_test(async (t) => {
  const d = await makeDoc(t, html);
  const r = d.createRange();
  const text = $(d, 'a').firstChild;
  r.setStart(text, 2);
  r.setEnd(text, 2);
  const rs = r.getClientRects();
  assert_equals(rs.length, 1, 'a collapsed range in text has one rect');
  assert_equals(rs[0].width, 0);
  assert_greater_than(rs[0].height, 0);
  assert_equals(r.getBoundingClientRect().width, 0);
}, 'a collapsed range');

promise_test(async (t) => {
  const d = await makeDoc(t, html);
  const r = d.createRange();
  r.selectNode($(d, 'b'));
  const rs = r.getClientRects();
  assert_equals(rs.length, 1);
  assert_array_equals(rect(rs[0]), rect($(d, 'b').getBoundingClientRect()));
  const n = d.createElement('div');
  n.style.display = 'none';
  d.body.appendChild(n);
  r.selectNode(n);
  assert_equals(r.getClientRects().length, 0, 'an element without a box');
  assert_array_equals(rect(r.getBoundingClientRect()), [0, 0, 0, 0]);
}, 'selecting elements');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=p style="width:60px;font:20px/20px monospace">aaa bbb ccc</div>');
  const r = d.createRange();
  r.selectNodeContents($(d, 'p'));
  const rs = r.getClientRects();
  assert_equals(rs.length, 3, 'one rect per line');
  assert_equals(rs[1].top - rs[0].top, 20, 'the line height');
  assert_equals(rs[2].top - rs[1].top, 20);
  assert_equals(r.getBoundingClientRect().height, rs[2].bottom - rs[0].top);
}, 'text on several lines');

promise_test(async (t) => {
  // §6.5: only the outermost selected elements contribute their border boxes (their descendants' boxes are inside).
  const d = await makeDoc(t, '<div id=p style="width:300px;font:20px/20px monospace"><span id=o style="display:inline-block;width:100px;height:20px"><b id=i style="display:inline-block;width:30px;height:10px"></b>ab</span></div>');
  const r = d.createRange();
  r.selectNodeContents($(d, 'p'));
  const rs = r.getClientRects();
  const widths = Array.from(rs, (x) => x.width);
  assert_true(widths.includes(100), 'the outer element');
  assert_false(widths.includes(30), 'the nested element is not added');
  r.selectNodeContents($(d, 'o'));
  assert_true(Array.from(r.getClientRects(), (x) => x.width).includes(30), 'but it is when its parent is not selected');
}, 'nested selected elements');

promise_test(async (t) => {
  // A range whose boundary is inside an element does not add that element, only the text it selects.
  const d = await makeDoc(t, '<div id=p style="width:300px;font:20px/20px monospace"><span id=o style="display:inline-block;width:100px">abcdef</span></div>');
  const r = d.createRange();
  r.setStart($(d, 'o').firstChild, 2);
  r.setEnd($(d, 'o').firstChild, 4);
  const rs = r.getClientRects();
  assert_equals(rs.length, 1);
  assert_less_than(rs[0].width, 100);
}, 'boundary points inside an element');
