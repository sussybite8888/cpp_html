// Port of the essentials of WPT css/cssom-view/scrollingElement.html and scrollingElement-quirks-dynamic-001.html /
// -002.html: Document.scrollingElement is the root element in standards mode and the body in quirks mode, unless the
// body is itself potentially scrollable (CSSOM View §6.2).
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

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="height:50px">x</div>');
  assert_equals(d.compatMode, 'CSS1Compat');
  assert_equals(d.scrollingElement, d.documentElement);
  assert_equals(d.scrollingElement, d.scrollingElement, 'the same object every time');
}, 'standards mode: the scrolling element is the root element');

test(() => {
  assert_true('scrollingElement' in Document.prototype);
  const d = Object.getOwnPropertyDescriptor(Document.prototype, 'scrollingElement');
  assert_equals(typeof d.get, 'function');
  assert_equals(d.set, undefined, 'readonly');
  assert_true(d.enumerable);
}, 'scrollingElement is a readonly attribute of Document');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="height:50px">x</div>', {quirks: true});
  assert_equals(d.compatMode, 'BackCompat');
  assert_equals(d.scrollingElement, d.body);
}, 'quirks mode: the scrolling element is the body');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div style="height:50px">x</div>', {quirks: true});
  // With overflow on the root, the body keeps its own overflow: a scroll container is potentially scrollable.
  d.documentElement.style.overflow = 'hidden';
  d.body.style.cssText = 'margin:0;overflow:scroll;height:100px';
  assert_equals(d.scrollingElement, null);
  d.body.style.overflow = 'visible';
  assert_equals(d.scrollingElement, d.body);
}, 'quirks mode: a body that scrolls itself is not the scrolling element');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="height:50px">x</div>', {quirks: true});
  assert_equals(d.scrollingElement, d.body);
  d.body.remove();
  assert_equals(d.scrollingElement, null, 'quirks mode without a body');
}, 'quirks mode: no body, no scrolling element');

test(() => {
  const d = document.implementation.createHTMLDocument('');
  d.documentElement.remove();
  assert_equals(d.scrollingElement, null);
}, 'no root element: null');
