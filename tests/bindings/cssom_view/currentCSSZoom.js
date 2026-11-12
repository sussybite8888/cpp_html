// Port of the essentials of WPT css/css-viewport/zoom/currentCSSZoom*.html (CSS Viewport 1 §3, Element.currentCSSZoom).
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
  const d = await makeDoc(t, '<div id=a><div id=b style="zoom:2"><div id=c style="zoom:1.5"></div></div></div><div id=n style="display:none"></div>');
  assert_equals($(d, 'a').currentCSSZoom, 1);
  assert_equals($(d, 'b').currentCSSZoom, 2);
  assert_equals($(d, 'c').currentCSSZoom, 3, 'zoom accumulates');
  assert_equals($(d, 'n').currentCSSZoom, 1, 'no box: 1');
  assert_equals(d.createElement('div').currentCSSZoom, 1);
  assert_equals(Object.getOwnPropertyDescriptor(Element.prototype, 'currentCSSZoom').set, undefined);
}, 'currentCSSZoom');
