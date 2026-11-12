// Port of the essentials of WPT css/cssom-view/scrollIntoView-nested.html and scrollIntoView-scrolling-box.html
// (CSSOM View §6.6): every scroll container between the element and the viewport scrolls, innermost first; container:
// "nearest" stops at the first.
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


const nested = `<div id=outer style="width:200px;height:150px;overflow:auto"><div style="height:100px"></div>
  <div id=inner style="width:150px;height:80px;overflow:auto"><div style="height:300px"></div><div id=t style="height:20px;width:20px"></div><div style="height:300px"></div></div>
  <div style="height:600px"></div></div>`;

promise_test(async (t) => {
  const d = await makeDoc(t, nested);
  const outer = $(d, 'outer'), inner = $(d, 'inner'), e = $(d, 't');
  e.scrollIntoView({block: 'start'});
  assert_equals(inner.scrollTop, 300, 'the inner container aligns the element at its top');
  assert_equals(outer.scrollTop, 100, 'then the outer one aligns the inner container');
}, 'both containers scroll');

promise_test(async (t) => {
  const d = await makeDoc(t, nested);
  const outer = $(d, 'outer'), inner = $(d, 'inner'), e = $(d, 't');
  e.scrollIntoView({block: 'start', container: 'nearest'});
  assert_equals(inner.scrollTop, 300);
  assert_equals(outer.scrollTop, 0, 'container: nearest leaves the outer one alone');
}, 'container: nearest');

promise_test(async (t) => {
  const d = await makeDoc(t, nested);
  const outer = $(d, 'outer'), inner = $(d, 'inner'), e = $(d, 't');
  e.scrollIntoView({block: 'center'});
  assert_equals(inner.scrollTop, 300 + 10 - 40, 'the 20px element centred in the 80px container');
  assert_equals(outer.scrollTop, 100 + 40 - 75, 'the inner container centred in the 150px one');
}, 'centring through two containers');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:hidden"><div style="height:400px"></div><div id=t style="height:10px"></div></div>');
  $(d, 't').scrollIntoView({block: 'end'});
  assert_equals($(d, 's').scrollTop, 310, 'overflow: hidden containers scroll too');
}, 'overflow hidden');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:auto;position:relative"><div style="height:400px"></div><div id=t style="position:fixed;top:0;height:10px;width:10px"></div></div>');
  $(d, 't').scrollIntoView();
  assert_equals($(d, 's').scrollTop, 0, 'a fixed box is not inside the scroller');
}, 'fixed positioning escapes the container');
