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
  const hidden = document.caretPositionFromPoint(2, 4);
  assert_equals(hidden.offsetNode, document.body, 'a position in a shadow tree is the host\'s place in its parent ...');
  assert_equals(hidden.offset, Array.prototype.indexOf.call(document.body.childNodes, host));
  assert_equals(document.caretPositionFromPoint(2, 4, {shadowRoots: [sr]}).offsetNode, inner.firstChild, '... unless the caller names the root');
  assert_equals(document.caretPositionFromPoint(2, 4, {shadowRoots: []}).offsetNode, document.body);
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
  setup('#outer{width:60px;height:60px}', '<div id=outer></div>');
  const outer = document.getElementById('outer');
  const sr1 = outer.attachShadow({mode: 'open'});
  sr1.innerHTML = '<div id=mid style="width:60px;height:60px"></div>';
  const sr2 = sr1.getElementById('mid').attachShadow({mode: 'open'});
  sr2.innerHTML = '<div id=in style="width:30px;height:30px">deep</div>';
  const deep = sr2.getElementById('in').firstChild;
  assert_equals(document.caretPositionFromPoint(2, 4).offsetNode, document.body, 'both roots hidden');
  assert_equals(document.caretPositionFromPoint(2, 4, {shadowRoots: [sr1]}).offsetNode, sr1, 'the outer root named: the position is the inner host\'s place in it');
  assert_equals(document.caretPositionFromPoint(2, 4, {shadowRoots: [sr2]}).offsetNode, deep, 'naming the inner root opens the outer one too');
}, 'nested shadow trees');

test(() => {
  setup('', '<input id=i value="hello world" style="position:absolute;left:0;top:0;border:0;padding:0;font:16px monospace;width:300px">' +
            '<textarea id=ta style="position:absolute;left:0;top:60px;border:0;padding:0;font:16px monospace;width:300px;height:80px">abc\ndef</textarea>');
  const input = document.getElementById('i'), ta = document.getElementById('ta');
  const probe = (x, y) => { const cp = document.caretPositionFromPoint(x, y); return [cp.offsetNode, cp.offset]; };
  const [n0, o0] = probe(1, 4);
  assert_equals(n0, input, 'the position is in the text control');
  assert_equals(o0, 0);
  const advance = 9.6;   // one monospace character at 16px
  const [n1, o1] = probe(advance * 3 + 1, 4);
  assert_equals(n1, input);
  assert_equals(o1, 3, 'an offset in the value');
  assert_equals(probe(290, 4)[1], 11, 'beyond the text: the end of the value');
  assert_equals(document.elementFromPoint(10, 10), input);
  const t1 = probe(advance * 2 + 1, 62);
  assert_equals(t1[0], ta);
  assert_equals(t1[1], 2);
  assert_equals(probe(advance * 2 + 1, 62 + 18)[1], 4 + 2, 'the second line: after the newline');
}, 'text controls report the offset in their value');

test(() => {
  // Measured in Chrome: at the start of an inline element's text the position is in that text node, not the end of the one before.
  setup('#t{margin:0}', '<p id=t>before <b id=b>bold</b> after</p>');
  const bold = document.getElementById('b').firstChild;
  let found = null;
  for (let x = 20; x < 200 && !found; x += 1) {
    const c = document.caretPositionFromPoint(x, 8);
    if (c && c.offsetNode === bold) found = c;
  }
  assert_true(found !== null, 'a position in the bold text');
  assert_equals(found.offset, 0);
}, 'the start of an inline element\'s text');

test(() => {
  setup('#h{display:inline-block;width:60px;height:20px}#t{margin:0}', '<p id=t>before <span id=h></span></p>');
  const sr = document.getElementById('h').attachShadow({mode: 'open'});
  sr.innerHTML = 'A-';
  const text = sr.firstChild;
  let found = null;
  for (let x = 40; x < 120 && !found; x += 0.5) {
    const c = document.caretPositionFromPoint(x, 8, {shadowRoots: [sr]});
    if (c && c.offsetNode === text) found = c;
  }
  assert_true(found !== null, 'a position in the opened shadow text');
  assert_equals(found.offset, 0);
}, 'the start of shadow text with the root opened');

test(() => {
  setup('input{margin:0;width:13px;height:13px;display:block}', '<input id=c1 type=checkbox><input id=rd type=radio>');
  const a = document.caretPositionFromPoint(5, 5), b = document.caretPositionFromPoint(5, 18);
  assert_equals(a.offsetNode, document.body);
  assert_equals(a.offset, 0);
  assert_equals(b.offsetNode, document.body);
  assert_equals(b.offset, 1);
}, 'over a checkbox or radio: before it in its parent');
