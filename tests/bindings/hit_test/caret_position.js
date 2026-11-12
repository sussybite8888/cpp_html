// CSSOM View §7 Document.caretPositionFromPoint and CaretPosition (WPT css/cssom-view/caretPositionFromPoint*.html): the
// position nearest the point, offsets by grapheme boundary, positions in shadow trees hidden unless the caller opts in.
function setup(css, html) {
  document.head.innerHTML = '<style>html,body{margin:0}body{font:16px monospace}' + css + '</style>';
  document.body.innerHTML = html;
}

test(() => {
  setup('#t{margin:0;width:200px}', '<p id=t>0123456789</p>');
  const text = document.getElementById('t').firstChild;
  const start = document.caretPositionFromPoint(0, 4);
  assert_true(start instanceof CaretPosition);
  assert_equals(start.offsetNode, text);
  assert_equals(start.offset, 0);
  const end = document.caretPositionFromPoint(190, 4);
  assert_equals(end.offsetNode, text, 'to the right of the text on its line: its end');
  assert_equals(end.offset, 10);
  let previous = -1;
  for (let x = 0; x < 100; x += 2) {
    const offset = document.caretPositionFromPoint(x, 4).offset;
    assert_true(offset >= previous, 'offsets never go back as x grows');
    previous = offset;
  }
  assert_true(previous >= 9, 'and they reach the end of the text');
}, 'offsets follow the nearest character boundary');

test(() => {
  setup('', '<div id=a style="height:30px"></div>');
  assert_equals(document.caretPositionFromPoint(-1, 0), null);
  assert_equals(document.caretPositionFromPoint(0, 1e9), null);
  assert_throws_js(TypeError, () => document.caretPositionFromPoint());
  assert_throws_js(TypeError, () => document.caretPositionFromPoint(1));
  const empty = document.caretPositionFromPoint(10, 10);
  assert_equals(empty.offsetNode, document.getElementById('a'), 'an empty element: inside it');
  assert_equals(empty.offset, 0);
}, 'outside the viewport and empty boxes');

test(() => {
  setup('#t{margin:0;width:200px;height:100px}', '<div id=t>one two three</div>');
  const text = document.getElementById('t').firstChild;
  const below = document.caretPositionFromPoint(10, 90);
  assert_equals(below.offsetNode, text, 'below the last line: that line');
  assert_true(below.offset > 0 && below.offset <= 13);
}, 'below the text');

test(() => {
  setup('', '<p id=t style="margin:0">ab<img id=i width=20 height=20>cd</p>');
  const p = document.getElementById('t');
  const index = Array.prototype.indexOf.call(p.childNodes, document.getElementById('i'));
  const before = document.caretPositionFromPoint(22, 10), after = document.caretPositionFromPoint(37, 10);
  assert_equals(before.offsetNode, p, 'the left half of a replaced box: before it');
  assert_equals(before.offset, index);
  assert_equals(after.offsetNode, p, 'the right half: after it');
  assert_equals(after.offset, index + 1);
}, 'an atomic inline');

test(() => {
  setup('#t{margin:0;width:200px}', '<p id=t>0123456789</p>');
  const cp = document.caretPositionFromPoint(40, 4);
  const rect = cp.getClientRect();
  assert_true(rect === null || rect instanceof DOMRect);
  if (rect) {
    assert_equals(rect.width, 0, 'a caret has no width');
    assert_true(rect.height > 0);
  }
}, 'getClientRect');

test(() => {
  setup('#h{width:60px;height:60px}', '<div id=h></div>');
  const host = document.getElementById('h');
  const sr = host.attachShadow({mode: 'open'});
  sr.innerHTML = '<style>#in{width:30px;height:30px}</style><div id=in>shadow</div>';
  const inner = sr.getElementById('in');
  assert_equals(document.caretPositionFromPoint(2, 4).offsetNode, host, 'a position in a shadow tree is the host\'s ...');
  assert_equals(document.caretPositionFromPoint(2, 4, {shadowRoots: [sr]}).offsetNode, inner.firstChild, '... unless the caller names the root');
  assert_equals(document.caretPositionFromPoint(2, 4, {shadowRoots: []}).offsetNode, host);
  assert_throws_js(TypeError, () => document.caretPositionFromPoint(2, 4, {shadowRoots: [document.body]}));
}, 'shadow trees');

test(() => {
  setup('#h{width:60px;height:60px}', '<div id=h></div>');
  const host = document.getElementById('h');
  const sr = host.attachShadow({mode: 'closed'});
  sr.innerHTML = '<div id=in style="width:30px;height:30px">shadow</div>';
  assert_equals(document.caretPositionFromPoint(2, 4, {shadowRoots: [sr]}).offsetNode, sr.getElementById('in').firstChild);
}, 'a closed shadow root can be named by the code that holds it');

test(() => {
  setup('', '<input id=i value="hello world" style="font:16px monospace;width:200px"><textarea id=ta style="position:absolute;top:60px;font:16px monospace">abc</textarea>');
  const input = document.getElementById('i');
  const cp = document.caretPositionFromPoint(10, 10);
  assert_equals(cp.offsetNode, input, 'the inner editor of a text control is answered by the control');
  assert_equals(document.elementFromPoint(10, 10), input);
}, 'text controls');
