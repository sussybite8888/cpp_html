// Retargeting (DOM §4.2.2.1) and image maps (HTML §4.8.14) in elementFromPoint and elementsFromPoint, and the top layer.
function setup(css, html) {
  document.head.innerHTML = '<style>html,body{margin:0}' + css + '</style>';
  document.body.innerHTML = html;
}
const ids = (list) => Array.from(list, (e) => e.id || e.localName).join(' ');

test(() => {
  setup('#h{width:60px;height:60px}', '<div id=h></div><div id=o></div>');
  const host = document.getElementById('h');
  const sr = host.attachShadow({mode: 'open'});
  sr.innerHTML = '<style>#in{width:30px;height:30px;background:red}</style><div id=in></div>';
  assert_equals(document.elementFromPoint(10, 10), host, 'seen from the document, a shadow tree is its host');
  assert_equals(document.elementFromPoint(45, 45), host);
  assert_equals(ids(document.elementsFromPoint(10, 10)).split(' ').filter((x) => x === 'in').length, 0, 'inner elements are not listed');
  assert_equals(document.elementsFromPoint(10, 10)[0], host);
}, 'elements in a shadow tree are retargeted to their host');

test(() => {
  setup('#h{width:60px;height:60px}', '<div id=h><span id=light style="display:block;width:20px;height:20px"></span></div>');
  const host = document.getElementById('h');
  const sr = host.attachShadow({mode: 'open'});
  sr.innerHTML = '<div id=wrap style="width:60px;height:60px"><slot></slot></div>';
  assert_equals(document.elementFromPoint(5, 5), document.getElementById('light'), 'slotted light-DOM content is in the document scope');
}, 'slotted content');

test(() => {
  setup('', '<div id=outer style="width:80px;height:80px"></div>');
  const a = document.getElementById('outer').attachShadow({mode: 'open'});
  a.innerHTML = '<div id=mid style="width:60px;height:60px"></div>';
  const b = a.getElementById('mid').attachShadow({mode: 'open'});
  b.innerHTML = '<div id=deep style="width:40px;height:40px"></div>';
  assert_equals(document.elementFromPoint(10, 10), document.getElementById('outer'), 'nested shadow trees climb out to the document');
}, 'nested shadow trees');

test(() => {
  setup('#i{display:block;width:100px;height:100px}',
        '<img id=i usemap="#m" width=100 height=100><map name=m><area id=d shape=default><area id=r shape=rect coords="10,10,50,50">' +
        '<area id=c shape=circle coords="75,75,10"><area id=p shape=poly coords="60,5,95,5,95,30"></map>');
  const at = (x, y) => document.elementFromPoint(x, y).id;
  assert_equals(at(30, 30), 'r');
  assert_equals(at(75, 75), 'c');
  assert_equals(at(90, 10), 'p');
  assert_equals(at(5, 5), 'd', 'a default area is used where no shape contains the point');
  document.getElementById('i').removeAttribute('usemap');
  assert_equals(at(30, 30), 'i', 'without a map the image itself');
}, 'image map areas');

test(() => {
  setup('#i{display:block;width:100px;height:100px}',
        '<img id=i usemap="#m" width=100 height=100><map name=m><area id=r shape=rect coords="0,0,50%,50%"></map>');
  assert_equals(document.elementFromPoint(40, 40).id, 'r', 'percentages are of the image box');
  assert_equals(document.elementFromPoint(60, 60).id, 'i');
}, 'percentage coordinates');

test(() => {
  setup('dialog{width:100px;height:60px;padding:0;border:0}', '<div id=page style="width:200px;height:200px"></div><dialog id=d>hi</dialog>');
  const d = document.getElementById('d');
  d.showModal();
  assert_equals(document.elementFromPoint(190, 190), d, 'the ::backdrop answers its dialog');
  assert_equals(document.elementFromPoint(5, 5).id === 'page', false, 'the page behind a modal dialog is inert');
  d.close();
  assert_equals(document.elementFromPoint(190, 190).id, 'page');
}, 'the top layer');

test(() => {
  setup('#a{position:absolute;left:0;top:0;width:40px;height:40px}', '<div id=a></div><div id=b inert style="position:absolute;left:0;top:0;width:40px;height:40px"></div>');
  assert_equals(document.elementFromPoint(5, 5).id, 'a', 'inert content is not hit');
}, 'inert');
