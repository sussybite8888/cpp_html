// Port of the essentials of WPT css/cssom-view/offsetWidthHeight and client-*.html rounding rules (CSSOM View §7):
// offsetWidth, offsetHeight, clientWidth, clientHeight, clientTop and clientLeft are integers rounded as Chrome does.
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
  const d = await makeDoc(t, '<div id=a style="width:100.5px;height:40.25px;padding:3.4px 5.6px;border:2px solid;margin:3.3px 4.7px"></div>');
  const a = $(d, 'a');
  assert_equals(a.offsetWidth, 116, '100.5 + 11.2 + 4 = 115.7');
  assert_equals(a.offsetHeight, 51, '40.25 + 6.8 + 4 = 51.05');
  assert_equals(a.clientWidth, 112, '100.5 + 11.2 = 111.7');
  assert_equals(a.clientHeight, 47);
  assert_equals(a.clientLeft, 2);
  assert_equals(a.clientTop, 2);
  assert_equals(a.offsetLeft, 5, '4.7 rounds');
  assert_equals(a.offsetTop, 3);
}, 'fractional sizes and positions');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:50.6px;height:20.7px;margin-left:10.5px"></div><div id=e style="width:0;height:0"></div><div id=t style="width:0.3px;height:0.3px"></div>');
  assert_equals($(d, 'a').offsetWidth, 51);
  assert_equals($(d, 'a').offsetHeight, 21);
  assert_equals($(d, 'a').offsetLeft, 11, 'ties round up');
  assert_equals($(d, 'e').offsetWidth, 0);
  assert_equals($(d, 't').offsetWidth, 0);
}, 'rounding');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:100px;height:100px;overflow:scroll;border:3px solid"></div><span id=s>text</span>');
  const a = $(d, 'a');
  assert_equals(a.offsetWidth, 106);
  assert_equals(a.clientWidth, 100, 'scrollbars take no room in the headless engine');
  assert_equals($(d, 's').clientWidth, 0, 'inline: 0');
  assert_equals($(d, 's').clientHeight, 0);
  assert_equals($(d, 's').clientTop, 0);
  assert_greater_than($(d, 's').offsetWidth, 0);
}, 'scroll containers and inline boxes');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:100px;height:100px;margin:10px;border:1px solid;box-sizing:border-box"></div>');
  const a = $(d, 'a');
  assert_equals(a.offsetWidth, 100);
  assert_equals(a.clientWidth, 98);
  assert_equals(a.offsetLeft, 10);
}, 'box-sizing: border-box');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:700px;height:900px"></div>', {width: 313, height: 171});
  assert_equals(d.documentElement.clientWidth, 313);
  assert_equals(d.documentElement.clientHeight, 171);
  assert_equals(d.body.clientWidth, 313);
  assert_equals(d.body.offsetWidth, 313);
  assert_equals(d.body.offsetHeight, 900);
  assert_equals(d.documentElement.offsetHeight, 900);
}, 'the root and body');
