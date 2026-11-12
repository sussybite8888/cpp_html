// Port of the essentials of WPT css/cssom-view/checkVisibility.html and dom/elements/Element-checkVisibility (CSSOM View
// §6.1 Element.checkVisibility()).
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
  const d = await makeDoc(t, `<div id=a>a</div><div id=n style="display:none"><div id=nc>c</div></div>
    <div id=ct style="display:contents"><span id=ctc>x</span></div><div id=v style="visibility:hidden"><span id=vc style="visibility:visible">y</span></div>
    <div id=o style="opacity:0"><div id=oc>z</div></div>`);
  const a = $(d, 'a');
  assert_true(a.checkVisibility());
  assert_false($(d, 'n').checkVisibility(), 'display: none');
  assert_false($(d, 'nc').checkVisibility(), 'inside display: none');
  assert_false($(d, 'ct').checkVisibility(), 'display: contents has no box');
  assert_true($(d, 'ctc').checkVisibility());
  assert_true($(d, 'v').checkVisibility(), 'visibility is only checked when asked');
  assert_false($(d, 'v').checkVisibility({checkVisibilityCSS: true}));
  assert_false($(d, 'v').checkVisibility({visibilityProperty: true}), 'the alias');
  assert_true($(d, 'vc').checkVisibility({checkVisibilityCSS: true}), 'visible again below');
  assert_true($(d, 'o').checkVisibility());
  assert_false($(d, 'o').checkVisibility({checkOpacity: true}));
  assert_false($(d, 'oc').checkVisibility({checkOpacity: true}), 'opacity of an ancestor');
  assert_false($(d, 'o').checkVisibility({opacityProperty: true}), 'the alias');
  assert_true(a.checkVisibility({}));
  assert_true(a.checkVisibility({checkOpacity: true, checkVisibilityCSS: true}));
}, 'display, visibility and opacity');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=h style="content-visibility:hidden;height:50px"><div id=hc>x</div></div><div id=au style="content-visibility:auto;height:50px"><div id=auc>y</div></div>');
  assert_true($(d, 'h').checkVisibility(), 'the element with content-visibility: hidden is itself visible');
  assert_false($(d, 'hc').checkVisibility(), 'its contents are skipped');
  assert_true($(d, 'au').checkVisibility());
  assert_true($(d, 'auc').checkVisibility());
}, 'content-visibility');

promise_test(async (t) => {
  const e = document.createElement('div');
  assert_false(e.checkVisibility(), 'disconnected');
  const d = await makeDoc(t, '<div id=a></div>');
  const el = $(d, 'a');
  el.remove();
  assert_false(el.checkVisibility());
}, 'elements outside the document');
