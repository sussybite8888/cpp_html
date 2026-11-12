// browser-editing: document.execCommand and the queryCommand* family (the execCommand spec subset Chrome pages use),
// with the input events Chrome fires for them (no beforeinput).
function setup(html) {
  document.body.innerHTML = html;
  document.body.offsetTop;
}
function select(node, start, end) {
  getSelection().setBaseAndExtent(node, start, node, end);
}

test(() => {
  setup('<div id=e contenteditable>abcd</div>');
  e.focus();
  select(e.firstChild, 1, 3);
  const types = [];
  const fn = (ev) => types.push(ev.type + ' ' + ev.inputType);
  e.addEventListener('beforeinput', fn);
  e.addEventListener('input', fn);
  assert_true(document.execCommand('bold'));
  assert_equals(e.innerHTML, 'a<b>bc</b>d');
  assert_true(document.queryCommandState('bold'));
  assert_equals(document.queryCommandValue('bold'), 'true');
  assert_equals(getSelection().toString(), 'bc');
  assert_true(document.execCommand('bold'));
  assert_equals(e.innerHTML, 'abcd');
  assert_false(document.queryCommandState('bold'));
  assert_equals(types.join(','), 'input formatBold,input formatBold');
}, 'bold toggles <b> and fires input without beforeinput');

test(() => {
  setup('<div id=e contenteditable>abcd</div>');
  e.focus();
  select(e.firstChild, 0, 4);
  document.execCommand('italic');
  document.execCommand('underline');
  assert_equals(e.innerHTML, '<i><u>abcd</u></i>');
  assert_true(document.queryCommandState('italic'));
  assert_true(document.queryCommandState('underline'));
  document.execCommand('italic');
  assert_equals(e.innerHTML, '<u>abcd</u>');
}, 'italic and underline');

test(() => {
  setup('<div id=e contenteditable><b>bold</b> plain</div>');
  e.focus();
  select(e.firstChild.firstChild, 1, 3);
  document.execCommand('bold');
  assert_equals(e.innerHTML, '<b>b</b>ol<b>d</b> plain');
}, 'removing bold splits the <b> around the selection');

test(() => {
  setup('<div id=e contenteditable>see here</div>');
  e.focus();
  select(e.firstChild, 4, 8);
  assert_true(document.execCommand('createLink', false, 'https://example.test/'));
  assert_equals(e.innerHTML, 'see <a href="https://example.test/">here</a>');
  assert_true(document.execCommand('unlink'));
  assert_equals(e.innerHTML, 'see here');
  assert_false(document.execCommand('createLink', false, ''));
}, 'createLink and unlink');

test(() => {
  setup('<div id=e contenteditable>abc</div>');
  e.focus();
  getSelection().collapse(e.firstChild, 1);
  const types = [];
  e.addEventListener('input', (ev) => types.push(ev.inputType + ':' + ev.data));
  assert_true(document.execCommand('insertText', false, 'XY'));
  assert_true(document.execCommand('delete'));
  assert_true(document.execCommand('forwardDelete'));
  assert_true(document.execCommand('insertLineBreak'));
  assert_true(document.execCommand('insertParagraph'));
  assert_equals(types.join(','), 'insertText:XY,deleteContentBackward:null,deleteContentForward:null,insertLineBreak:null,insertParagraph:null');
  assert_true(document.execCommand('undo'));
  assert_true(document.execCommand('undo'));
  assert_equals(e.innerHTML, 'aXc');
  assert_true(document.execCommand('redo'));
  assert_equals(e.innerHTML, 'aX<br>c');
}, 'insertText, delete, forwardDelete, line breaks, paragraphs, undo and redo');

test(() => {
  setup('<p id=p>static</p><div id=e contenteditable>x</div>');
  getSelection().collapse(p.firstChild, 1);
  assert_false(document.execCommand('insertText', false, 'no'));
  assert_false(document.queryCommandEnabled('bold'));
  assert_true(document.queryCommandEnabled('selectAll'));
  assert_true(document.queryCommandSupported('insertParagraph'));
  assert_equals(p.textContent, 'static');
  assert_true(document.execCommand('selectAll'));
  assert_equals(getSelection().toString().replace(/\n/g, ''), 'staticx');
  assert_false(document.execCommand('paste'));
  assert_false(document.execCommand('copy'));
  assert_equals(document.queryCommandValue('defaultParagraphSeparator'), 'div');
}, 'enablement outside editable content');

test(() => {
  setup('<input id=i value=hello>');
  i.focus();
  i.setSelectionRange(5, 5);
  assert_true(document.execCommand('insertText', false, ' world'));
  assert_equals(i.value, 'hello world');
  assert_true(document.execCommand('selectAll'));
  assert_equals(i.selectionStart, 0);
  assert_equals(i.selectionEnd, 11);
  assert_true(document.execCommand('delete'));
  assert_equals(i.value, '');
  assert_true(document.execCommand('undo'));
  assert_equals(i.value, 'hello world');
  assert_false(document.execCommand('bold'));
}, 'execCommand in a focused text control');

test(() => {
  setup('<p id=p>x</p>');
  document.designMode = 'on';
  getSelection().collapse(p.firstChild, 1);
  assert_true(document.execCommand('insertText', false, 'y'));
  assert_equals(p.textContent, 'xy');
  document.designMode = 'off';
  assert_false(document.execCommand('insertText', false, 'z'));
}, 'designMode makes the document editable');

test(() => {
  setup('<div id=e contenteditable>ab</div>');
  e.focus();
  getSelection().collapse(e.firstChild, 2);
  let nested;
  e.addEventListener('input', () => { nested = document.execCommand('insertText', false, 'N'); }, {once: true});
  document.execCommand('insertText', false, 'c');
  assert_false(nested);
  assert_equals(e.textContent, 'abc');
}, 'a nested execCommand from an input listener does nothing');

test(() => {
  setup('<div id=e contenteditable>ab<span id=s contenteditable=false>X<a href=h>Y</a>Z</span>c<a href=k>d</a></div>');
  e.focus();
  getSelection().selectAllChildren(e);
  assert_true(document.execCommand('unlink'));
  assert_equals(e.innerHTML, 'ab<span id="s" contenteditable="false">X<a href="h">Y</a>Z</span>cd');
}, 'unlink leaves links inside a contenteditable=false island');
