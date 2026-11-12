// Hostile inputs for every CSSOM View member layout implements: extreme numbers, detached and removed nodes, ranges over
// changing trees, elements without boxes, deep nesting. Nothing may crash or hang; the answers are the neutral ones.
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


const extremes = [0, -0, 1, -1, 0.5, 1e9, -1e9, 1e300, -1e300, Infinity, -Infinity, NaN, 2 ** 31, -(2 ** 31), 2 ** 53];

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=s style="width:100px;height:100px;overflow:scroll"><div style="width:400px;height:500px"></div></div>');
  const s = $(d, 's');
  for (const v of extremes) {
    s.scrollTop = v;
    s.scrollLeft = v;
    assert_true(Number.isFinite(s.scrollTop) && s.scrollTop >= 0 && s.scrollTop <= 400, 'scrollTop ' + v + ' -> ' + s.scrollTop);
    assert_true(Number.isFinite(s.scrollLeft) && s.scrollLeft >= 0 && s.scrollLeft <= 300);
    await s.scrollTo(v, v);
    await s.scrollBy(v, v);
    await s.scroll({left: v, top: v});
    s.getBoundingClientRect();
    s.scrollIntoView({block: 'center', inline: 'center'});
  }
  d.documentElement.scrollTop = 1e300;
  d.documentElement.scrollBy(Infinity, -Infinity);
  assert_true(Number.isFinite(d.defaultView.scrollY));
}, 'extreme scroll offsets');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:100px;height:100px"><span id=b>text</span></div>');
  const a = $(d, 'a'), b = $(d, 'b');
  const detached = d.createElement('div');
  detached.innerHTML = '<p>x</p><span>y</span>';
  const members = (e) => {
    e.getBoundingClientRect(); e.getClientRects(); e.checkVisibility(); e.scrollIntoView(); e.scrollTo(1, 1); e.scrollBy(1, 1);
    return [e.scrollTop, e.scrollLeft, e.scrollWidth, e.scrollHeight, e.clientTop, e.clientLeft, e.clientWidth, e.clientHeight,
            e.offsetParent, e.offsetTop, e.offsetLeft, e.offsetWidth, e.offsetHeight, e.currentCSSZoom];
  };
  for (const e of [detached, detached.firstChild, detached.lastChild]) {
    const r = members(e);
    assert_equals(r.filter((x) => typeof x === 'number' && x !== 0 && x !== 1).length, 0, 'detached elements answer 0');
  }
  a.remove();
  members(a);
  members(b);
  const r = d.createRange();
  r.selectNodeContents(a);
  a.remove();
  assert_equals(r.getClientRects().length, 0);
  assert_equals(r.getBoundingClientRect().width, 0);
}, 'detached and removed nodes');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a><b>one</b> two <i>three</i></div>');
  const r = d.createRange();
  r.selectNodeContents($(d, 'a'));
  const live = () => { r.getClientRects(); r.getBoundingClientRect(); };
  live();
  $(d, 'a').firstChild.remove();
  live();
  r.setStart(d.body, 0);
  r.setEnd(d.documentElement, 2);
  live();
  r.selectNode(d.documentElement);
  live();
  r.setStart(d, 0);
  r.setEnd(d, d.childNodes.length);
  live();
  const other = document.implementation.createHTMLDocument('x');
  r.selectNodeContents(other.body);
  live();
  assert_equals(r.getClientRects().length, 0, 'a range in a document without a browsing context');
}, 'ranges over changing trees and other documents');

promise_test(async (t) => {
  let html = '';
  const depth = 300;
  for (let i = 0; i < depth; i++) html += '<div style="overflow:auto;width:' + (400 - i) + 'px;height:50px;position:relative">';
  html += '<span id=leaf>x</span>';
  for (let i = 0; i < depth; i++) html += '</div>';
  const d = await makeDoc(t, html);
  const leaf = $(d, 'leaf');
  leaf.scrollIntoView({block: 'end', inline: 'center'});
  leaf.getBoundingClientRect();
  assert_not_equals(leaf.offsetParent, null);
  leaf.checkVisibility({checkOpacity: true, checkVisibilityCSS: true});
  d.documentElement.scrollHeight;
}, 'deeply nested scroll containers');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="width:1e9px;height:1e9px"></div><div id=b style="margin-left:-1e9px;width:10px;height:10px"></div><div id=c style="transform:scale(1e30) rotate(1e300rad);width:10px;height:10px"></div><div id=n style="transform:matrix(0,0,0,0,0,0);width:10px;height:10px"></div>');
  for (const id of ['a', 'b', 'c', 'n']) {
    const e = $(d, id);
    e.getBoundingClientRect(); e.getClientRects();
    e.scrollIntoView();
    getComputedStyle = d.defaultView.getComputedStyle;
    const cs = d.defaultView.getComputedStyle(e);
    cs.width; cs.transform; cs.marginLeft; cs.top;
    e.offsetWidth; e.clientWidth; e.scrollWidth;
  }
  d.defaultView.scrollTo(0, 0);
}, 'enormous and degenerate geometry');

promise_test(async (t) => {
  const d = await makeDoc(t, '<div id=a style="display:none;overflow:scroll"><div id=b></div></div><div id=c style="display:contents"><div id=e></div></div><svg id=s width=50 height=40><rect id=r width=10 height=10></rect><text id=tx x=5 y=20>hi</text></svg>');
  for (const id of ['a', 'b', 'c', 'e', 's', 'r', 'tx']) {
    const el = $(d, id);
    if (!el) continue;  // a build without SVG elements (svg-dom is deferred) has no <svg> to look up
    el.getBoundingClientRect(); el.getClientRects(); el.scrollIntoView(); el.checkVisibility();
    el.scrollTop = 5; el.scrollLeft = 5;
    el.clientWidth; el.scrollHeight;
    d.defaultView.getComputedStyle(el).width;
  }
  if ($(d, 's')) {
    const r = d.createRange();
    r.selectNodeContents($(d, 's'));
    r.getClientRects();
  }
}, 'elements without boxes and foreign subtrees');
