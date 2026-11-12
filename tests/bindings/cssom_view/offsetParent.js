// Port of the essentials of WPT css/cssom-view/offsetParent-*.html and table-offsetParent.html (CSSOM View §7):
// HTMLElement.offsetParent, offsetTop and offsetLeft.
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
  const d = await makeDoc(t, `<div id=a><div id=b style="position:relative;left:3px;top:4px"><div id=c style="margin:5px 0 0 6px;height:10px"></div></div></div>
    <div id=f style="position:fixed;left:10px;top:20px;width:5px;height:5px"></div>`);
  assert_equals($(d, 'c').offsetParent, $(d, 'b'));
  assert_equals($(d, 'b').offsetParent, d.body, 'no positioned ancestor: the body');
  assert_equals($(d, 'a').offsetParent, d.body);
  assert_equals($(d, 'f').offsetParent, null, 'fixed');
  assert_equals(d.body.offsetParent, null);
  assert_equals(d.documentElement.offsetParent, null);
}, 'positioned ancestors, body, fixed and root');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div id=a style="position:relative;margin-left:20px;margin-top:30px;border:4px solid;padding:7px;width:200px">
    <div id=b style="margin:5px 0 0 6px;width:50px;height:10px"></div></div>`);
  const b = $(d, 'b');
  assert_equals(b.offsetParent, $(d, 'a'));
  assert_equals(b.offsetLeft, 7 + 6, 'from the padding edge of the offsetParent');
  assert_equals(b.offsetTop, 7 + 5);
  assert_equals($(d, 'a').offsetLeft, 20, 'from the initial containing block');
  assert_equals($(d, 'a').offsetTop, 30);
}, 'offsetTop and offsetLeft are measured from the padding edge');

promise_test(async (t) => {
  const d = await makeDoc(t, `<table id=t style="margin:10px;border-spacing:0"><tr><td id=td style="padding:0;width:20px;height:10px"><div id=in></div></td></tr></table>
    <div id=p style="position:relative"><table><tr><td><div id=q></div></td></tr></table></div>`);
  assert_equals($(d, 'in').offsetParent, $(d, 'td'), 'td is an offsetParent of its static descendants');
  assert_equals($(d, 'td').offsetParent, $(d, 't'));
  assert_equals($(d, 't').offsetParent, d.body);
  assert_equals($(d, 'q').offsetParent, d.querySelector('#p td'));
  const pos = d.createElement('div');
  pos.style.position = 'absolute';
  $(d, 'td').appendChild(pos);
  assert_equals(pos.offsetParent, d.body, 'td only counts for static elements: a positioned box skips it');
  const pos2 = d.createElement('div');
  pos2.style.position = 'relative';
  const inner = d.createElement('div');
  pos2.appendChild(inner);
  $(d, 'td').appendChild(pos2);
  assert_equals(inner.offsetParent, pos2);
}, 'table cells and tables');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div id=s style="position:relative;width:100px;height:60px;overflow:auto"><div style="height:30px"></div><div id=t style="height:10px;width:10px"></div><div style="height:300px"></div></div>`);
  const s = $(d, 's'), e = $(d, 't');
  assert_equals(e.offsetTop, 30);
  s.scrollTop = 20;
  assert_equals(e.offsetTop, 30, 'scrolling does not change offsetTop');
}, 'scroll offsets do not count');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div id=a style="position:relative;width:200px;height:200px"><div id=b style="transform:translate(40px,50px);width:10px;height:10px"></div></div>`);
  assert_equals($(d, 'b').offsetLeft, 0, 'transforms do not count');
  assert_equals($(d, 'b').offsetTop, 0);
  assert_equals($(d, 'b').offsetParent, $(d, 'a'));
}, 'transforms do not count');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:100px;font:20px/20px monospace"><span id=s>aaa bbb ccc ddd</span></div>');
  const s = $(d, 's');
  const first = s.getClientRects()[0];
  assert_equals(s.offsetLeft, first.left, 'inline: the first line box');
  assert_equals(s.offsetTop, first.top);
  assert_equals(s.offsetHeight, s.getBoundingClientRect().height, 'size of the union of the line boxes');
}, 'inline boxes');
