// Port of the essentials of WPT css/cssom-view/scrollIntoView-*.html (CSSOM View §6.6 "scroll an element into view"): the
// block and inline alignment options in the viewport.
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


const page = '<div style="width:1000px;height:1500px;position:relative"><div id=t style="position:absolute;left:400px;top:600px;width:100px;height:60px;background:blue"></div></div>';

promise_test(async (t) => {
  const d = await makeDoc(t, page);
  const w = d.defaultView, e = $(d, 't');
  e.scrollIntoView();
  assert_array_equals([w.scrollX, w.scrollY], [200, 600], 'inline nearest (the box is right of the viewport: end edges align), block start');
}, 'scrollIntoView() aligns the block start and brings the box in nearest');

promise_test(async (t) => {
  const d = await makeDoc(t, page);
  const w = d.defaultView, e = $(d, 't');
  e.scrollIntoView({block: 'start', inline: 'start'});
  assert_array_equals([w.scrollX, w.scrollY], [400, 600]);
  e.scrollIntoView({block: 'end', inline: 'end'});
  assert_array_equals([w.scrollX, w.scrollY], [200, 460]);
  e.scrollIntoView({block: 'center', inline: 'center'});
  assert_array_equals([w.scrollX, w.scrollY], [300, 530]);
}, 'start, end and center');

promise_test(async (t) => {
  const d = await makeDoc(t, page);
  const w = d.defaultView, e = $(d, 't');
  w.scrollTo(380, 580);
  e.scrollIntoView({block: 'nearest', inline: 'nearest'});
  assert_array_equals([w.scrollX, w.scrollY], [380, 580], 'already fully visible: nothing moves');
  w.scrollTo(0, 0);
  e.scrollIntoView({block: 'nearest', inline: 'nearest'});
  assert_array_equals([w.scrollX, w.scrollY], [200, 460], 'below and to the right: align the end edges');
  w.scrollTo(900, 1000);
  e.scrollIntoView({block: 'nearest', inline: 'nearest'});
  assert_array_equals([w.scrollX, w.scrollY], [400, 600], 'above and to the left: align the start edges');
}, 'nearest scrolls the least');

promise_test(async (t) => {
  const d = await makeDoc(t, page);
  const w = d.defaultView, e = $(d, 't');
  e.scrollIntoView(true);
  assert_equals(w.scrollY, 600, 'true is block: start');
  e.scrollIntoView(false);
  assert_equals(w.scrollY, 460, 'false is block: end');
  e.scrollIntoView({});
  assert_equals(w.scrollY, 600, 'the default is block: start');
}, 'boolean argument');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:5000px;height:5000px"></div>');
  const w = d.defaultView;
  const small = d.createElement('div');
  small.style.cssText = 'position:absolute;left:1000px;top:1000px;width:10px;height:10px';
  d.body.appendChild(small);
  small.scrollIntoView({block: 'end', inline: 'end'});
  assert_array_equals([w.scrollX, w.scrollY], [1010 - 300, 1010 - 200]);
  const big = d.createElement('div');
  big.style.cssText = 'position:absolute;left:100px;top:100px;width:2000px;height:2000px';
  d.body.appendChild(big);
  w.scrollTo(150, 150);
  big.scrollIntoView({block: 'nearest', inline: 'nearest'});
  assert_array_equals([w.scrollX, w.scrollY], [150, 150], 'a box covering the viewport stays');
}, 'sizes against the viewport');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=n style="display:none"></div>');
  const w = d.defaultView;
  $(d, 'n').scrollIntoView();
  assert_array_equals([w.scrollX, w.scrollY], [0, 0], 'no box: nothing happens');
  const p = $(d, 'n').scrollIntoView();
  assert_true(p instanceof w.Promise);
}, 'an element without a box');
