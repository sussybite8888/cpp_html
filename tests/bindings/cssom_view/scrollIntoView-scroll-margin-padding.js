// Port of the essentials of WPT css/css-scroll-snap/scroll-margin-*.html and scroll-padding-*.html as they apply to
// scrollIntoView (CSS Scroll Snap 1 §3-§4): scroll-margin grows the box, scroll-padding shrinks the scrollport.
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
  const d = await makeDoc(t, '<div id=s style="width:200px;height:100px;overflow:auto"><div style="height:300px"></div><div id=t style="height:20px;scroll-margin-top:15px;scroll-margin-bottom:5px"></div><div style="height:300px"></div></div>');
  const s = $(d, 's'), e = $(d, 't');
  e.scrollIntoView({block: 'start'});
  assert_equals(s.scrollTop, 300 - 15);
  e.scrollIntoView({block: 'end'});
  assert_equals(s.scrollTop, 300 + 20 + 5 - 100);
}, 'scroll-margin of the element');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:200px;height:100px;overflow:auto;scroll-padding-top:12px;scroll-padding-bottom:8px"><div style="height:300px"></div><div id=t style="height:20px"></div><div style="height:300px"></div></div>');
  const s = $(d, 's'), e = $(d, 't');
  e.scrollIntoView({block: 'start'});
  assert_equals(s.scrollTop, 300 - 12);
  e.scrollIntoView({block: 'end'});
  assert_equals(s.scrollTop, 320 + 8 - 100);
  e.scrollIntoView({block: 'center'});
  assert_equals(s.scrollTop, 310 - (12 + 92) / 2);
}, 'scroll-padding of the container');
