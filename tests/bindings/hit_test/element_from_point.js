// CSSOM View §5 Document.elementFromPoint (WPT css/cssom-view/elementFromPoint.html, elementFromPoint-001..): the topmost
// element under a viewport point, null outside the viewport.
function setup(css, html) {
  document.head.innerHTML = '<style>html,body{margin:0}div,span,img{box-sizing:border-box}' + css + '</style>';
  document.body.innerHTML = html;
}
const id = (e) => e ? (e.id || e.localName) : null;
// What is under a point where no box is: the canvas, i.e. the root element; in quirks mode <body> also fills the viewport.
const isCanvas = (e) => e === document.documentElement || e === document.body;

test(() => {
  setup('#a{position:absolute;left:10px;top:20px;width:100px;height:50px;background:red}',
        '<div id=a></div>');
  assert_equals(document.elementFromPoint(10, 20), document.getElementById('a'), 'top-left corner is inside');
  assert_equals(document.elementFromPoint(109.9, 69.9), document.getElementById('a'), 'bottom-right is inside');
  assert_true(isCanvas(document.elementFromPoint(110, 30)), 'the right edge is outside');
  assert_true(isCanvas(document.elementFromPoint(50, 70)), 'the bottom edge is outside');
}, 'a box is hit on its half-open area');

test(() => {
  setup('', '<div id=a style="height:30px"></div>');
  assert_equals(document.elementFromPoint(-1, 5), null);
  assert_equals(document.elementFromPoint(5, -0.5), null);
  assert_equals(document.elementFromPoint(1e9, 5), null);
  assert_equals(document.elementFromPoint(5, 1e9), null);
  assert_equals(document.elementFromPoint(5, 5), document.getElementById('a'));
}, 'a point outside the viewport hits nothing');

test(() => {
  assert_throws_js(TypeError, () => document.elementFromPoint());
  assert_throws_js(TypeError, () => document.elementFromPoint(1));
  assert_throws_js(TypeError, () => document.elementFromPoint(NaN, 1));
  assert_throws_js(TypeError, () => document.elementFromPoint(1, Infinity));
  assert_true(document.elementFromPoint('5', '5') !== null, 'numeric strings convert');
}, 'arguments are converted as doubles');

test(() => {
  setup('#under{position:absolute;left:0;top:0;width:60px;height:60px;background:#ccc}' +
        '#none{position:absolute;left:0;top:0;width:60px;height:60px;pointer-events:none}' +
        '#kid{position:absolute;left:30px;top:30px;width:20px;height:20px;pointer-events:auto}',
        '<div id=under></div><div id=none><div id=kid></div></div>');
  assert_equals(id(document.elementFromPoint(10, 10)), 'under', 'pointer-events: none is skipped');
  assert_equals(id(document.elementFromPoint(35, 35)), 'kid', 'a child opts back in');
}, 'pointer-events');

test(() => {
  setup('div{position:absolute;left:0;top:0;width:60px;height:60px}#hidden{visibility:hidden}#child{visibility:visible;width:20px;height:20px}',
        '<div id=back></div><div id=hidden><div id=child></div></div>');
  assert_equals(id(document.elementFromPoint(10, 10)), 'child');
  assert_equals(id(document.elementFromPoint(40, 40)), 'back', 'visibility: hidden is not hit');
}, 'visibility: hidden');

test(() => {
  setup('div{position:absolute;left:0;top:0;width:60px;height:60px}#gone{display:none}',
        '<div id=back></div><div id=gone></div>');
  assert_equals(id(document.elementFromPoint(10, 10)), 'back');
}, 'display: none');

test(() => {
  setup('#clip{overflow:hidden;width:20px;height:20px}#in{width:60px;height:60px}', '<div id=clip><div id=in></div></div>');
  assert_equals(id(document.elementFromPoint(10, 10)), 'in');
  assert_true(isCanvas(document.elementFromPoint(30, 10)), 'the part outside the overflow clip is not there');
}, 'overflow: hidden');

test(() => {
  setup('#a{position:absolute;left:0;top:0;width:40px;height:20px;background:red;transform:translate(100px,50px) rotate(90deg);transform-origin:0 0}',
        '<div id=a></div>');
  // The box is turned a quarter about its top-left corner: it now covers x 80..100, y 50..90.
  assert_equals(id(document.elementFromPoint(90, 70)), 'a');
  assert_true(isCanvas(document.elementFromPoint(120, 60)));
}, 'transforms');

test(() => {
  setup('#a{width:40px;height:40px;border-radius:20px;background:red}', '<div id=a></div>');
  assert_equals(id(document.elementFromPoint(20, 20)), 'a');
  assert_true(isCanvas(document.elementFromPoint(1, 1)), 'outside the rounded corner');
}, 'border-radius');

test(() => {
  setup('#a{width:60px;height:60px;background:red;clip-path:circle(20px at 30px 30px)}', '<div id=a></div>');
  assert_equals(id(document.elementFromPoint(30, 30)), 'a');
  assert_true(isCanvas(document.elementFromPoint(3, 3)));
}, 'clip-path');

test(() => {
  setup('#f{float:left;width:30px;height:30px}#b{height:30px;background:#0f0}', '<div id=f></div><div id=b></div>');
  assert_equals(id(document.elementFromPoint(10, 10)), 'f', 'a float is above block backgrounds');
  assert_equals(id(document.elementFromPoint(100, 10)), 'b');
}, 'floats');

test(() => {
  setup('div{position:absolute;left:0;top:0;width:50px;height:50px}#p{z-index:0}#n{z-index:-1}#a{z-index:2;left:30px}#b{z-index:1;left:20px}',
        '<div id=p><div id=n></div></div><div id=b></div><div id=a></div>');
  assert_equals(id(document.elementFromPoint(5, 5)), 'n');
  assert_equals(id(document.elementFromPoint(25, 5)), 'b');
  assert_equals(id(document.elementFromPoint(35, 5)), 'a');
}, 'z-index');

test(() => {
  setup('#t{margin:0;width:150px;font:16px monospace}', '<p id=t>some <b id=b>bold</b> text</p>');
  assert_equals(id(document.elementFromPoint(2, 4)), 't', 'a text node answers its parent element');
  assert_equals(id(document.elementFromPoint(60, 4)), 'b');
  assert_equals(id(document.elementFromPoint(140, 4)), 't');
}, 'text');

test(() => {
  setup('#tall{height:3000px}#fx{position:fixed;left:0;top:0;width:20px;height:20px}', '<div id=tall></div><div id=fx></div>');
  window.scrollTo(0, 500);
  assert_equals(id(document.elementFromPoint(100, 100)), 'tall');
  assert_equals(id(document.elementFromPoint(5, 5)), 'fx');
  window.scrollTo(0, 0);
}, 'the viewport scroll offset and fixed positioning');

test(() => {
  setup('#d{width:100px;height:100px}', '<div id=d></div>');
  const d = document.getElementById('d');
  assert_equals(document.elementFromPoint(5, 5), d);
  d.remove();
  assert_true(isCanvas(document.elementFromPoint(5, 5)));
  document.body.appendChild(d);
  assert_equals(document.elementFromPoint(5, 5), d, 'a changed document is laid out first');
}, 'a mutated document is up to date');

test(() => {
  setup('#f{position:absolute;left:10px;top:10px;width:100px;height:80px;border:0}', '<iframe id=f srcdoc="<p id=p>hi</p>"></iframe>');
  assert_equals(id(document.elementFromPoint(20, 20)), 'f', 'a frame is answered by its owner element');
}, 'an iframe');

test(() => {
  setup('#t{width:60px;height:60px}', '<table><tr><td id=a style="width:20px;height:20px;padding:0"></td><td id=b style="width:20px;padding:0"></td></tr></table>');
  assert_equals(id(document.elementFromPoint(12, 12)), 'a');
}, 'a table cell');

test(() => {
  // Script removes what is under the point (and its parent) or replaces the whole body, then asks again at once: hit testing
  // must see the layout of the new DOM, never the one of the removed nodes.
  setup('#p{width:100px;height:100px}#c{width:50px;height:50px;background:red}', '<div id=p><div id=c></div></div>');
  for (let i = 0; i < 20; ++i) {
    const c = document.getElementById('c'), p = document.getElementById('p');
    assert_equals(document.elementFromPoint(10, 10), c, 'round ' + i);
    assert_equals(document.caretPositionFromPoint(10, 10).offsetNode, c);
    c.remove();
    assert_equals(document.elementFromPoint(10, 10), p, 'the child is gone');
    p.remove();
    assert_true(isCanvas(document.elementFromPoint(10, 10)), 'the parent is gone too');
    assert_true(document.caretPositionFromPoint(10, 10) !== undefined);
    document.body.innerHTML = '<div id=p><div id=c></div></div>';
    assert_equals(document.elementFromPoint(10, 10), document.getElementById('c'), 'replaced body');
    document.body.innerHTML = '';
    assert_true(isCanvas(document.elementFromPoint(10, 10)));
    assert_equals(document.elementsFromPoint(10, 10).includes(document.getElementById('c')), false);
    document.body.innerHTML = '<div id=p><div id=c></div></div>';
  }
}, 'hit testing right after script mutates the DOM');
