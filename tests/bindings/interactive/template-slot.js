// html-interactive-scripting: HTMLTemplateElement (HTML §4.12.3), HTMLSlotElement (HTML §4.12.4), HTMLMenuElement.
// Page: template-slot.html.
test(function () {
  var t = document.getElementById('t');
  assert_true(t instanceof HTMLTemplateElement);
  var content = t.content;
  assert_true(content instanceof DocumentFragment);
  assert_equals(t.content, content, '[SameObject]');
  assert_equals(t.childNodes.length, 0);
  assert_equals(content.childNodes.length, 2);
  assert_not_equals(content.ownerDocument, document, 'the template contents owner document');
  assert_equals(content.ownerDocument, document.createElement('template').content.ownerDocument);
  var deep = t.cloneNode(true);
  assert_equals(deep.content.childNodes.length, 2);
  assert_equals(t.cloneNode(false).content.childNodes.length, 0);
  var imported = document.importNode(content, true);
  document.getElementById('root').appendChild(imported);
  assert_array_equals(log, ['template'], 'template scripts never ran, so their imported clones run');
  assert_equals(t.shadowRootMode, '');
  t.shadowRootMode = 'Closed';
  assert_equals(t.shadowRootMode, 'closed');
  assert_equals(t.shadowRootSlotAssignment, 'named');
  t.setAttribute('shadowrootslotassignment', 'MANUAL');
  assert_equals(t.shadowRootSlotAssignment, 'manual');
  t.shadowRootDelegatesFocus = true;
  assert_true(t.hasAttribute('shadowrootdelegatesfocus'));
  t.htmlFor = 'x';
  assert_equals(t.getAttribute('for'), 'x');
}, 'template contents, cloning and reflection');

test(function () {
  var s = document.getElementById('s');
  assert_true(s instanceof HTMLSlotElement);
  assert_equals(s.name, 'x');
  assert_array_equals(s.assignedNodes(), [], 'not in a shadow tree');
  assert_array_equals(s.assignedNodes({flatten: true}), [], 'flatten outside a shadow tree');
  assert_array_equals(s.assignedElements(), []);
  s.assign();
  assert_throws_js(TypeError, function () { s.assign({}); });
}, 'HTMLSlotElement outside a shadow tree');

// Shadow hosts are plain HTML elements, which have wrappers only once html-elements-core claims HTMLElement.
test_skip_until('html-elements-core', function () {
  var host = document.createElement('div');
  document.getElementById('root').appendChild(host);
  var a = document.createElement('span'), b = document.createElement('b');
  b.slot = 'x';
  host.append(a, b);
  var root = host.attachShadow({mode: 'open', slotAssignment: 'manual'});
  var s = document.createElement('slot');
  root.appendChild(s);
  assert_array_equals(s.assignedNodes(), []);
  s.assign(b);
  assert_array_equals(s.assignedNodes(), [b]);
  assert_equals(b.assignedSlot, s);
}, 'manual slot assignment');

test(function () {
  var m = document.getElementById('root');
  assert_true(m instanceof HTMLMenuElement);
  assert_false(m.compact);
  m.compact = true;
  assert_true(m.hasAttribute('compact'));
}, 'HTMLMenuElement');
