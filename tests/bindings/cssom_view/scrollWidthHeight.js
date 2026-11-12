// Port of the essentials of WPT css/cssom-view/scrollWidthHeight.xht (CSSOM View §6.4): scrollWidth and scrollHeight
// of scroll containers, of boxes with visible overflow, with padding, borders and in the root.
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
  const d = await makeDoc(t, `<div id=a style="width:100px;height:50px;overflow:hidden"><div style="width:300px;height:200px"></div></div>
    <div id=b style="width:100px;height:50px"><div style="width:300px;height:200px"></div></div>
    <div id=c style="width:100px;height:50px;overflow:auto"></div>`);
  const a = $(d, 'a'), b = $(d, 'b'), c = $(d, 'c');
  assert_equals(a.scrollWidth, 300);
  assert_equals(a.scrollHeight, 200);
  assert_equals(a.clientWidth, 100);
  assert_equals(a.clientHeight, 50);
  assert_equals(b.scrollWidth, 300, 'visible overflow counts too');
  assert_equals(b.scrollHeight, 200);
  assert_equals(c.scrollWidth, 100, 'no overflow: the padding box');
  assert_equals(c.scrollHeight, 50);
}, 'scrollWidth/scrollHeight of containers with and without overflow');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div id=a style="width:100px;height:50px;padding:10px;border:5px solid;overflow:auto"><div style="width:300px;height:200px"></div></div>
    <div id=b style="width:100px;height:50px;padding:10px;border:5px solid"><div style="width:300px;height:200px"></div></div>`);
  const a = $(d, 'a'), b = $(d, 'b');
  assert_equals(a.clientWidth, 120, 'padding box without borders');
  assert_equals(a.clientHeight, 70);
  assert_equals(a.clientTop, 5);
  assert_equals(a.clientLeft, 5);
  assert_equals(a.scrollWidth, 320, 'start padding + content + end padding in a scroll container');
  assert_equals(a.scrollHeight, 220);
  assert_equals(b.scrollWidth, 310, 'a box that does not scroll has no end padding in its overflow');
  assert_equals(b.scrollHeight, 210);
}, 'padding and borders');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:700px;height:900px"></div>');
  assert_equals(d.documentElement.scrollWidth, 700);
  assert_equals(d.documentElement.scrollHeight, 900);
  assert_equals(d.scrollingElement.scrollWidth, 700);
  assert_equals(d.documentElement.clientWidth, 300);
  assert_equals(d.documentElement.clientHeight, 200);
}, 'the root reports the document size and the viewport');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:50px;height:20px"></div><span id=s>x</span><div id=n style="display:none"></div>');
  assert_equals($(d, 'a').scrollWidth, 50);
  assert_equals($(d, 's').scrollWidth, 0, 'inline boxes have no scroll area');
  assert_equals($(d, 'n').scrollWidth, 0, 'no box');
  assert_equals($(d, 'n').scrollHeight, 0);
}, 'boxes without a scroll area report 0');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:100.5px;height:20.25px;overflow:hidden"><div style="width:150.6px;height:60.4px"></div></div>');
  assert_equals($(d, 'a').scrollWidth, 151, 'rounded to whole pixels');
  assert_equals($(d, 'a').scrollHeight, 60);
  assert_equals($(d, 'a').clientWidth, 101);
  assert_equals($(d, 'a').clientHeight, 20);
}, 'fractional sizes are rounded');
