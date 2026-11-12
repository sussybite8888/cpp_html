// browser-editing: typing and deleting in text controls and contenteditable through the cpp_html_test hook, with the
// Input Events Level 2 sequence (keydown, keypress, textInput, beforeinput, input, keyup) Chrome fires.
function setup(html) {
  document.body.innerHTML = html;
  document.body.offsetTop;
}
function rec(types) {
  const log = [];
  const fn = (e) => log.push(e.type + (e instanceof InputEvent ? ' ' + e.inputType + ' ' + (e.data === null ? 'null' : "'" + e.data + "'") : ''));
  for (const t of types) addEventListener(t, fn, true);
  log.stop = () => { for (const t of types) removeEventListener(t, fn, true); };
  return log;
}

test(() => {
  setup('<input id=i>');
  i.focus();
  const log = rec(['keydown', 'keypress', 'textInput', 'beforeinput', 'input', 'keyup']);
  cpp_html_test.type('a');
  log.stop();
  assert_equals(i.value, 'a');
  assert_equals(log.join(','), "keydown,keypress,textInput,beforeinput insertText 'a',input insertText 'a',keyup");
}, 'typing a character fires textInput, beforeinput and input between keypress and keyup');

test(() => {
  setup('<input id=i>');
  i.focus();
  let before, input;
  i.addEventListener('beforeinput', (e) => { before = e; }, {once: true});
  i.addEventListener('input', (e) => { input = e; }, {once: true});
  cpp_html_test.type('x');
  assert_true(before instanceof InputEvent);
  assert_true(before.isTrusted && before.bubbles && before.cancelable && before.composed);
  assert_false(input.cancelable);
  assert_true(input.bubbles && input.composed);
  assert_equals(input.data, 'x');
  assert_false(input.isComposing);
  assert_array_equals(before.getTargetRanges(), []);
}, 'beforeinput and input attributes in a text control');

test(() => {
  setup('<input id=i value=keep>');
  i.focus();
  i.addEventListener('beforeinput', (e) => e.preventDefault());
  cpp_html_test.type('zz');
  cpp_html_test.press('Backspace');
  assert_equals(i.value, 'keep');
}, 'a cancelled beforeinput prevents the edit');

test(() => {
  setup('<input id=i value=hello>');
  i.focus();
  i.setSelectionRange(5, 5);
  cpp_html_test.press('ArrowLeft');
  cpp_html_test.press('ArrowLeft');
  cpp_html_test.type('X');
  assert_equals(i.value, 'helXlo');
  assert_equals(i.selectionStart, 4);
  cpp_html_test.press('ArrowLeft', 1);  // Shift
  assert_equals(i.selectionStart, 3);
  assert_equals(i.selectionEnd, 4);
  cpp_html_test.type('Y');
  assert_equals(i.value, 'helYlo');
  const log = rec(['input']);
  cpp_html_test.press('Backspace');
  cpp_html_test.press('Delete');
  log.stop();
  assert_equals(i.value, 'helo');
  assert_equals(log.join(','), 'input deleteContentBackward null,input deleteContentForward null');
}, 'caret keys, selection extension, Backspace and Delete in an input');

test(() => {
  setup('<input id=i value="one two three">');
  i.focus();
  i.setSelectionRange(13, 13);
  const log = rec(['input']);
  cpp_html_test.press('Backspace', 4);  // Alt: a word
  log.stop();
  assert_equals(i.value, 'one two ');
  assert_equals(log.join(','), 'input deleteWordBackward null');
  cpp_html_test.press('ArrowLeft', 4);
  assert_equals(i.selectionStart, 4);
}, 'Alt+Backspace deletes a word, Alt+Left moves by word');

test(() => {
  setup('<textarea id=t></textarea>');
  t.focus();
  const log = rec(['input']);
  cpp_html_test.type('a');
  cpp_html_test.press('Enter');
  cpp_html_test.type('b');
  log.stop();
  assert_equals(t.value, 'a\nb');
  assert_equals(log.join(','), "input insertText 'a',input insertLineBreak null,input insertText 'b'");
}, 'Enter in a textarea inserts a line break');

test(() => {
  setup('<textarea id=t cols=10 rows=3>abc\nde\nfghi</textarea>');
  t.focus();
  t.setSelectionRange(3, 3);
  cpp_html_test.press('ArrowDown');
  assert_equals(t.selectionStart, 6, 'end of the shorter line');
  cpp_html_test.press('ArrowDown');
  assert_equals(t.selectionStart, 10, 'the goal x is kept');
  cpp_html_test.press('Home');
  assert_equals(t.selectionStart, 7);
  cpp_html_test.press('End', 1);
  assert_equals(t.selectionEnd, 11);
}, 'line moves keep the goal x; Home and End go to the line ends');

test(() => {
  setup('<input id=i maxlength=4 value=ab>');
  i.focus();
  i.setSelectionRange(2, 2);
  cpp_html_test.type('cdef');
  assert_equals(i.value, 'abcd');
}, 'maxlength limits what the user types');

test(() => {
  setup('<div id=e contenteditable></div>');
  e.focus();
  const log = rec(['beforeinput', 'input']);
  cpp_html_test.type('hi you');
  log.stop();
  assert_equals(e.innerHTML, 'hi you');
  assert_equals(log.length, 12);
  assert_equals(log[0], "beforeinput insertText 'h'");
  cpp_html_test.type(' ');
  assert_equals(e.innerHTML, 'hi you&nbsp;');
}, 'typing in an empty contenteditable; trailing spaces stay visible as no-break spaces');

test(() => {
  setup('<div id=e contenteditable>abc</div>');
  e.focus();
  getSelection().collapse(e.firstChild, 2);
  let ranges;
  e.addEventListener('beforeinput', (ev) => { ranges = ev.getTargetRanges(); }, {once: true});
  cpp_html_test.press('Backspace');
  assert_equals(e.innerHTML, 'ac');
  assert_equals(ranges.length, 1);
  assert_true(ranges[0] instanceof StaticRange);
  assert_equals(ranges[0].startContainer, e.firstChild);
  assert_equals(ranges[0].startOffset, 1);
  assert_equals(ranges[0].endOffset, 2);
}, 'beforeinput in contenteditable has the target range');

test(() => {
  setup('<div id=e contenteditable><p>abcd</p></div>');
  e.focus();
  getSelection().collapse(e.firstChild.firstChild, 2);
  const log = rec(['input']);
  cpp_html_test.press('Enter');
  assert_equals(e.innerHTML, '<p>ab</p><p>cd</p>');
  cpp_html_test.press('Backspace');
  assert_equals(e.innerHTML, '<p>abcd</p>');
  cpp_html_test.press('Enter', 1);  // Shift+Enter
  assert_equals(e.innerHTML, '<p>ab<br>cd</p>');
  log.stop();
  assert_equals(log.join(','), 'input insertParagraph null,input deleteContentBackward null,input insertLineBreak null');
}, 'Enter splits a paragraph, Backspace joins it again, Shift+Enter inserts a <br>');

test(() => {
  setup('<div id=e contenteditable>text</div>');
  e.focus();
  getSelection().collapse(e.firstChild, 4);
  cpp_html_test.press('Enter');
  cpp_html_test.type('more');
  assert_equals(e.innerHTML, 'text<div>more</div>');
}, 'Enter in text directly in the editing host starts a <div>');

test(() => {
  setup('<div id=e contenteditable>ab</div>');
  e.focus();
  getSelection().collapse(e.firstChild, 2);
  cpp_html_test.compositionStart();
  cpp_html_test.compositionUpdate('k');
  cpp_html_test.compositionEnd('ka');
  assert_equals(e.textContent, 'abka');
}, 'composition commits its text through the editor');

test(() => {
  setup('<div id=e contenteditable>abc</div><input id=i>');
  const host = e, input = i;
  host.focus();
  getSelection().collapse(host.firstChild, 3);
  host.addEventListener('beforeinput', () => host.remove(), {once: true});
  cpp_html_test.type('x');
  cpp_html_test.press('Enter');
  assert_false(document.body.contains(host));
  assert_equals(host.textContent, 'abc');
  input.focus();
  input.addEventListener('input', () => input.remove(), {once: true});
  cpp_html_test.type('yy');
  assert_false(document.body.contains(input));
  assert_equals(input.value, 'y');
}, 'listeners that remove the edited element do not break later input');

test(() => {
  setup('<div id=e contenteditable>ab<span id=s contenteditable=false>XYZ</span>cd</div>');
  e.focus();
  const cd = e.lastChild;
  getSelection().collapse(cd, 1);
  cpp_html_test.press('ArrowLeft');
  cpp_html_test.press('ArrowLeft');
  assert_false(s.contains(getSelection().anchorNode), 'ArrowLeft steps over the island');
  getSelection().collapse(cd, 0);
  cpp_html_test.press('Backspace');
  assert_equals(e.innerHTML, 'abcd');
  cpp_html_test.press('Backspace');
  assert_equals(e.innerHTML, 'acd');
}, 'Backspace and the arrow keys treat a contenteditable=false span as one unit');

test(() => {
  setup('<div id=e contenteditable>ab<span id=s contenteditable=false>XYZ</span>cd</div>');
  e.focus();
  getSelection().collapse(e.firstChild, 2);
  cpp_html_test.press('Delete');
  assert_equals(e.innerHTML, 'abcd');
}, 'Delete before a contenteditable=false span removes it whole');

test(() => {
  setup('<div id=e contenteditable>ab<span id=s contenteditable=false>XYZ</span>cd</div>');
  e.focus();
  getSelection().collapse(s.firstChild, 1);
  cpp_html_test.type('Q');
  cpp_html_test.press('Backspace');
  assert_equals(e.innerHTML, 'ab<span id="s" contenteditable="false">XYZ</span>cd');
}, 'typing with the caret inside a contenteditable=false span changes nothing');

const kBlockIsland = '<div id=e contenteditable><p id=a>one</p><div id=s contenteditable=false>BL<b>O</b>CK</div><p id=b>two</p></div>';
const kIslandOuter = '<div id="s" contenteditable="false">BL<b>O</b>CK</div>';

test(() => {
  setup(kBlockIsland);
  e.focus();
  getSelection().collapse(a.firstChild, 3);
  cpp_html_test.press('Delete');
  assert_equals(e.innerHTML, '<p id="a">one</p><p id="b">two</p>');
  assert_equals(getSelection().anchorNode, a.firstChild);
  assert_equals(getSelection().anchorOffset, 3);
  setup(kBlockIsland);
  e.focus();
  getSelection().collapse(a.firstChild, 3);
  assert_true(document.execCommand('forwardDelete'));
  assert_equals(e.innerHTML, '<p id="a">one</p><p id="b">two</p>');
}, 'Delete before a block contenteditable=false island removes it whole and keeps both paragraphs');

test(() => {
  setup(kBlockIsland);
  e.focus();
  getSelection().collapse(b.firstChild, 0);
  cpp_html_test.press('Backspace');
  assert_equals(e.innerHTML, '<p id="a">one</p><p id="b">two</p>');
  assert_equals(getSelection().anchorNode, b.firstChild);
  setup(kBlockIsland);
  e.focus();
  getSelection().collapse(b.firstChild, 0);
  assert_true(document.execCommand('delete'));
  assert_equals(e.innerHTML, '<p id="a">one</p><p id="b">two</p>');
}, 'Backspace after a block island removes it whole on the first press');

test(() => {
  setup('<div id=e contenteditable><p id=a>one</p><p id=s contenteditable=false>BLOCK</p><p id=b>two</p></div>');
  e.focus();
  getSelection().collapse(a.firstChild, 3);
  cpp_html_test.press('Delete');
  assert_equals(e.innerHTML, '<p id="a">one</p><p id="b">two</p>');
  setup('<div id=e contenteditable><p id=a>one</p><div id=s contenteditable=false>BLOCK</div></div>');
  e.focus();
  getSelection().collapse(a.firstChild, 3);
  cpp_html_test.press('Delete');
  assert_equals(e.innerHTML, '<p id="a">one</p>');
}, 'a <p contenteditable=false> island and a trailing island go whole');

test(() => {
  setup(kBlockIsland);
  e.focus();
  getSelection().setBaseAndExtent(a.firstChild, 1, s.firstChild, 2);
  cpp_html_test.press('Backspace');
  assert_equals(e.innerHTML, '<p id="a">o</p>' + kIslandOuter + '<p id="b">two</p>');
  assert_equals(s.outerHTML, kIslandOuter);
}, 'a selection from a paragraph into a block island deletes up to the island and leaves it untouched');

test(() => {
  setup('<div id=e contenteditable>abc</div><p id=o>outside</p>');
  e.focus();
  assert_equals(getSelection().anchorNode, e.firstChild, 'focus() puts the caret at the start of the host');
  getSelection().collapse(o.firstChild, 2);
  cpp_html_test.type('Q');
  assert_equals(e.innerHTML, 'abc');
  assert_equals(o.innerHTML, 'outside');
}, 'a selection moved out of the host after focus() makes typing do nothing');

test(() => {
  setup('<input id=i value=abc>');
  i.focus();
  i.select();
  const kMeta = 8;
  cpp_html_test.press('x', kMeta);
  assert_equals(i.value, '');
  cpp_html_test.press('v', kMeta);
  cpp_html_test.press('v', kMeta);
  assert_equals(i.value, 'abcabc');
  cpp_html_test.press('z', kMeta);
  assert_equals(i.value, 'abc');
}, 'Command+X, V and Z cut, paste and undo in a text field');
