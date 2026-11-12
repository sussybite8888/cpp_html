// Port of the essentials of WPT css/cssom-view/HTMLBody-ScrollArea_quirksmode.html (CSSOM View §6.4): in quirks mode the
// body stands for the viewport (scroll offsets, client size, scroll size) and the root element is an ordinary box.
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
  const d = await makeDoc(t, '<div style="width:600px;height:900px"></div>', {quirks: true});
  assert_equals(d.compatMode, 'BackCompat');
  assert_equals(d.body.clientWidth, 300, 'the body reports the viewport');
  assert_equals(d.body.clientHeight, 200);
  assert_equals(d.body.scrollWidth, 600);
  assert_equals(d.body.scrollHeight, 900);
  assert_equals(d.documentElement.scrollTop, 0);
}, 'client and scroll size of the body in quirks mode');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:600px;height:900px"></div>', {quirks: true});
  d.body.scrollTop = 120;
  d.body.scrollLeft = 40;
  assert_equals(d.defaultView.scrollY, 120);
  assert_equals(d.defaultView.scrollX, 40);
  assert_equals(d.body.scrollTop, 120);
  assert_equals(d.documentElement.scrollTop, 0, 'the root element does not scroll the viewport in quirks mode');
  d.documentElement.scrollTop = 300;
  assert_equals(d.defaultView.scrollY, 120);
  d.body.scrollTop = 100000;
  assert_equals(d.body.scrollTop, 700);
}, 'scrolling the body scrolls the viewport');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="width:600px;height:900px"></div>');
  d.documentElement.scrollTop = 120;
  assert_equals(d.defaultView.scrollY, 120);
  assert_equals(d.body.scrollTop, 0, 'the body is an ordinary box in standards mode');
  d.body.scrollTop = 50;
  assert_equals(d.defaultView.scrollY, 120);
  assert_equals(d.body.clientHeight, 900, 'the body is as tall as its content');
}, 'standards mode: the root element scrolls the viewport');
