// browser-editing: Selection.modify (Chrome's layout-based caret movement), mouse selection (click, double click,
// triple click, drag, Shift+click) and selectionchange.
function setup(html) {
  document.body.innerHTML = html;
  document.body.style.margin = '0';
  document.body.offsetTop;
}

test(() => {
  setup('<p id=p>hello world, again</p>');
  const s = getSelection();
  s.collapse(p.firstChild, 0);
  s.modify('move', 'forward', 'word');
  assert_equals(s.focusOffset, 5);
  s.modify('extend', 'forward', 'word');
  assert_equals(s.toString(), ' world');
  s.modify('extend', 'backward', 'character');
  assert_equals(s.toString(), ' worl');
  s.modify('move', 'right', 'character');
  assert_true(s.isCollapsed);
  assert_equals(s.focusOffset, 10, 'a range collapses to its end');
  s.modify('move', 'backward', 'lineboundary');
  assert_equals(s.focusOffset, 0);
  s.modify('extend', 'forward', 'documentboundary');
  assert_equals(s.toString(), 'hello world, again');
}, 'Selection.modify by word, character and boundaries');

test(() => {
  setup('<div id=d style="width:5ch;font:16px monospace">aaa bbb ccc</div>');
  const s = getSelection();
  s.collapse(d.firstChild, 1);
  s.modify('move', 'forward', 'line');
  assert_equals(s.focusOffset, 5);
  s.modify('move', 'forward', 'line');
  assert_equals(s.focusOffset, 9);
  s.modify('move', 'backward', 'line');
  assert_equals(s.focusOffset, 5);
}, 'Selection.modify by line follows the wrapped lines');

test(() => {
  setup('<p id=p>abc</p>');
  const s = getSelection();
  s.collapse(p.firstChild, 1);
  s.modify('jump', 'forward', 'word');
  s.modify('move', 'up', 'word');
  s.modify('move', 'forward', 'chapter');
  assert_equals(s.focusOffset, 1);
}, 'invalid modify arguments are ignored');

test(() => {
  setup('<p id=p style="margin:0;font:16px monospace">one <span id=w>two</span> three</p>');
  const r = w.getBoundingClientRect();
  cpp_html_test.click(r.left + 2, r.top + r.height / 2);
  const s = getSelection();
  assert_equals(s.type, 'Caret');
  assert_equals(s.focusNode, w.firstChild);
  cpp_html_test.dblclick(r.left + r.width / 2, r.top + r.height / 2);
  assert_equals(s.toString(), 'two');
  cpp_html_test.click(r.left + r.width / 2, r.top + r.height / 2, 0, 3);
  assert_equals(s.toString(), 'one two three');
}, 'click places a caret, double click selects a word, triple click a paragraph');

test(() => {
  setup('<p id=p style="margin:0;font:16px monospace">drag across</p>');
  const r = p.getBoundingClientRect();
  cpp_html_test.mouseMove(r.left + 1, r.top + 5);
  cpp_html_test.mouseDown(r.left + 1, r.top + 5);
  cpp_html_test.mouseMove(r.left + 16 * 0.6 * 4, r.top + 5, 1);
  cpp_html_test.mouseUp(r.left + 16 * 0.6 * 4, r.top + 5);
  assert_true(getSelection().toString().startsWith('dra'), getSelection().toString());
}, 'dragging selects text');

test(() => {
  setup('<input id=i value="alpha beta" style="font:16px monospace">');
  const r = i.getBoundingClientRect();
  cpp_html_test.dblclick(r.right - 6, r.top + r.height / 2);
  assert_equals(i.selectionStart, 6);
  assert_equals(i.selectionEnd, 10);
  assert_equals(document.activeElement, i);
}, 'double click in a text field selects the word in its value');

test(() => {
  setup('<p id=p style="user-select:none">no</p><p id=q>yes</p>');
  getSelection().selectAllChildren(q);
  const r = p.getBoundingClientRect();
  cpp_html_test.click(r.left + 2, r.top + 5);
  assert_equals(getSelection().toString(), 'yes');
}, 'user-select: none does not start a selection');

promise_test(async () => {
  setup('<div id=e contenteditable>abc</div>');
  let changes = 0;
  document.addEventListener('selectionchange', () => ++changes);
  e.focus();
  getSelection().collapse(e.firstChild, 0);
  await new Promise((r) => setTimeout(r, 0));
  changes = 0;
  cpp_html_test.press('ArrowRight');
  await new Promise((r) => setTimeout(r, 0));
  assert_greater_than(changes, 0);
}, 'caret movement schedules selectionchange');

test(() => {
  setup('<p id=p style="margin:0">no selection here</p><p id=q>but here</p>');
  getSelection().selectAllChildren(q);
  const targets = [];
  p.addEventListener('selectstart', (e) => { targets.push(e.target.nodeName); e.preventDefault(); });
  const r = p.getBoundingClientRect();
  cpp_html_test.dblclick(r.left + 20, r.top + 5);
  assert_equals(getSelection().toString(), 'but here');
  assert_equals(targets[0], '#text');
  let fired = 0;
  document.addEventListener('selectstart', () => ++fired, {once: true});
  document.execCommand('selectAll');
  assert_equals(fired, 1);
}, 'selectstart fires at the start node and cancelling it keeps the selection');
