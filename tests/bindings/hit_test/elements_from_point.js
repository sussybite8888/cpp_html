// CSSOM View §5 Document.elementsFromPoint (WPT css/cssom-view/elementsFromPoint-simple.html and -inline): every element
// under the point, top-most first, each once, the root element last.
function setup(css, html) {
  document.head.innerHTML = '<style>html,body{margin:0}div,span{box-sizing:border-box}' + css + '</style>';
  document.body.innerHTML = html;
}
const ids = (list) => Array.from(list, (e) => e.id || e.localName).join(' ');

test(() => {
  setup('div{position:absolute;left:0;top:0;width:50px;height:50px}#c{z-index:3;width:10px}#b{z-index:2}#a{z-index:1}',
        '<div id=a><span id=sp>text</span></div><div id=b></div><div id=c></div>');
  assert_equals(ids(document.elementsFromPoint(5, 5)), 'c b sp a body html', 'topmost first, the span before its parent box');
  assert_equals(ids(document.elementsFromPoint(30, 40)), 'b a body html', 'only what is under the point');
}, 'order is paint order, top-most first');

test(() => {
  setup('', '<div id=a style="height:20px"></div>');
  assert_equals(document.elementsFromPoint(-1, 5).length, 0);
  assert_equals(document.elementsFromPoint(5, 1e9).length, 0);
  const list = document.elementsFromPoint(5, 100);
  assert_equals(list[list.length - 1], document.documentElement, 'the root element is always last');
  assert_true(Array.isArray(list), 'a sequence is an array');
}, 'outside the viewport, and the root element');

test(() => {
  assert_throws_js(TypeError, () => document.elementsFromPoint());
  assert_throws_js(TypeError, () => document.elementsFromPoint(NaN, 0));
}, 'argument conversion');

test(() => {
  setup('div{position:absolute;left:0;top:0;width:60px;height:60px}#none{pointer-events:none}#hid{visibility:hidden}',
        '<div id=a></div><div id=none></div><div id=hid></div><div id=top></div>');
  assert_equals(ids(document.elementsFromPoint(10, 10)), 'top a body html', 'pointer-events: none and hidden boxes are not listed');
}, 'what is skipped');

test(() => {
  setup('#o{width:30px;height:30px;overflow:hidden}#in{width:60px;height:60px}', '<div id=o><div id=in></div></div>');
  assert_equals(ids(document.elementsFromPoint(40, 10)), 'body html');
  assert_equals(ids(document.elementsFromPoint(10, 10)), 'in o body html');
}, 'clipped content is not listed');

test(() => {
  setup('#a{width:100px;height:40px}#b{margin-top:-20px;height:40px}', '<div id=a><span id=s>some text here</span></div><div id=b></div>');
  assert_equals(ids(document.elementsFromPoint(5, 30)), 'b a body html', 'a block over a block');
  assert_equals(ids(document.elementsFromPoint(5, 5)), 's a body html', 'inline content in front of its block');
}, 'inline content and overlapping blocks');

test(() => {
  setup('#f{float:left;width:40px;height:40px}#t{height:40px}', '<div id=f></div><div id=t>text beside the float</div>');
  assert_equals(ids(document.elementsFromPoint(20, 10)), 'f t body html', 'text adds nothing of its own, its block does when its box is hit');
  assert_equals(ids(document.elementsFromPoint(100, 10)), 't body html');
}, 'text beside a float');

test(() => {
  setup('', '<img id=m usemap="#mp" width=100 height=100 style="display:block"><map name=mp><area id=a shape=rect coords="0,0,50,50"></map>');
  assert_equals(document.elementFromPoint(10, 10).id, 'a', 'the area is what is hit');
  assert_equals(ids(document.elementsFromPoint(10, 10)), 'm body html', 'but the list has the image only');
}, 'image map areas');
