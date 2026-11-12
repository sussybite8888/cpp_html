// Port of the essentials of WPT css/cssom/getComputedStyle-resolved-value-*.html and css-transforms/
// transform-resolved-value (CSSOM §9): the resolved values of the properties that depend on layout.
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


const cs = (d, id, pseudo) => d.defaultView.getComputedStyle($(d, id), pseudo);

promise_test(async (t) => {
  const d = await makeDoc(t, `<div id=a style="width:50%;height:auto;padding:10px;margin:5px"><div id=b style="width:auto;height:25px"></div></div>
    <div id=c style="box-sizing:border-box;width:100px;height:40px;padding:10px;border:2px solid"></div>
    <div id=i style="display:none;width:30px;height:auto"></div><span id=s>x</span>`);
  assert_equals(cs(d, 'a').width, '150px', '50% of the 300px containing block');
  assert_equals(cs(d, 'b').width, '150px', 'auto: the used width');
  assert_equals(cs(d, 'b').height, '25px');
  assert_equals(cs(d, 'a').height, '25px', 'auto: the used height');
  assert_equals(cs(d, 'c').width, '100px', 'border-box sizing: the border box');
  assert_equals(cs(d, 'c').height, '40px');
  assert_equals(cs(d, 'i').width, '30px', 'no box: the computed value');
  assert_equals(cs(d, 'i').height, 'auto');
  assert_equals(cs(d, 's').width, 'auto', 'inline boxes keep the computed value');
}, 'width and height are used values');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div style="width:200px"><div id=a style="margin:10% auto;width:100px;height:5px;padding:5%"></div>
    <div id=b style="margin-left:auto;width:50px;height:5px"></div><div id=c style="margin:1px 2px 3px 4px;padding:6px"></div></div>`);
  const a = cs(d, 'a');
  assert_equals(a.marginTop, '20px', 'a percentage resolves against the width');
  assert_equals(a.marginBottom, '20px');
  assert_equals(a.marginLeft, '40px', 'auto margins centre: the used value');
  assert_equals(a.marginRight, '40px', '(200 - 100 - 2*10) / 2');
  assert_equals(a.paddingTop, '10px');
  assert_equals(cs(d, 'b').marginLeft, '150px');
  assert_equals(cs(d, 'b').marginRight, '0px');
  assert_equals(cs(d, 'c').marginTop, '1px');
  assert_equals(cs(d, 'c').paddingLeft, '6px');
}, 'margins and paddings');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div style="position:relative;width:200px;height:100px;padding:10px">
    <div id=a style="position:absolute;left:20px;top:10%;width:30px;height:20px"></div>
    <div id=b style="position:absolute;width:30px;height:20px;margin:3px"></div>
    <div id=c style="position:absolute;right:5px;bottom:7px;width:30px;height:20px"></div>
    <div id=r style="position:relative;left:11px;top:auto;bottom:4px"></div>
    <div id=s style="position:static;left:5px;top:auto"></div>
    <div id=k style="position:sticky;top:auto"></div></div>`);
  assert_equals(cs(d, 'a').left, '20px');
  assert_equals(cs(d, 'a').top, '12px', '10% of the padding box height (120)');
  assert_equals(cs(d, 'b').left, '10px', 'auto: the used offset from the padding edge, without the margin');
  assert_equals(cs(d, 'b').right, '174px', 'padding box 220 - (10 + 3 + 30) - 3');
  assert_equals(cs(d, 'c').right, '5px');
  assert_equals(cs(d, 'r').left, '11px');
  assert_equals(cs(d, 'r').right, '-11px', 'relative: the negative of the opposite side');
  assert_equals(cs(d, 'r').top, '-4px');
  assert_equals(cs(d, 's').left, '5px');
  assert_equals(cs(d, 's').top, 'auto');
  assert_equals(cs(d, 'k').top, 'auto');
}, 'insets of positioned boxes');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div id=a style="width:100px;height:40px;transform:translate(10px,20px) scale(2)"></div>
    <div id=b style="width:100px;height:40px;transform:translate(50%,25%)"></div>
    <div id=c style="width:100px;height:40px;transform:rotate(90deg)"></div>
    <div id=d style="width:100px;height:40px"></div><div id=e style="display:none;transform:translate(5px,5px)"></div>
    <div id=f style="width:100px;height:40px;transform:rotateY(180deg)"></div>`);
  assert_equals(cs(d, 'a').transform, 'matrix(2, 0, 0, 2, 10, 20)');
  assert_equals(cs(d, 'b').transform, 'matrix(1, 0, 0, 1, 50, 10)', 'percentages use the border box');
  assert_equals(cs(d, 'c').transform, 'matrix(0, 1, -1, 0, 0, 0)');
  assert_equals(cs(d, 'd').transform, 'none');
  assert_equals(cs(d, 'e').transform, 'none', 'no box');
  assert_equals(cs(d, 'f').transform, 'matrix3d(-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1)');
  assert_equals(cs(d, 'a').transformOrigin, '50px 20px');
}, 'transform and transform-origin');

promise_test(async (t) => {
  const d = await makeDoc(t, `<div id=g style="display:grid;grid-template-columns:50px 1fr 2fr;grid-template-rows:20px auto;width:305px;gap:5px">
    <div style="grid-column:1/3"></div><div style="height:30px"></div></div><div id=n style="display:grid;grid-template-columns:none"></div>`);
  assert_equals(cs(d, 'g').gridTemplateColumns, '50px 81.6562px 163.344px', 'used track sizes: 305 - 10 gaps - 50 shared 1fr : 2fr');
  assert_equals(cs(d, 'g').gridTemplateRows, '20px 0px', 'the second item is auto-placed beside the first, row 2 is empty');
  assert_equals(cs(d, 'n').gridTemplateColumns, 'none');
}, 'grid track lists');

promise_test(async (t) => {
  const d = await makeDoc(t, '<style>#a::before{content:"abc";display:block;width:40px;height:10px}</style><div id=a>x</div>');
  const s = cs(d, 'a', '::before');
  assert_equals(s.width, '40px');
  assert_equals(s.height, '10px');
}, 'pseudo-elements');
