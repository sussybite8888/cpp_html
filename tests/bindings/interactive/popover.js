// html-interactive-scripting: the popover API (HTML §6.12). The HTMLElement members showPopover/hidePopover/
// togglePopover are bound by html-elements-core's HTMLElement manifest, which forwards them to the popover algorithms
// of this package (contract request); until both are on main these tests report SKIP. Dialog elements are the
// popovers because plain HTML elements get wrappers only with HTMLElement's manifest. Page: popover.html.
function nextTask() { return new Promise(function (resolve) { setTimeout(resolve, 0); }); }
var $ = function (id) { return document.getElementById(id); };

test_skip_until('html-elements-core', function () {
  var a = $('a'), b = $('b'), c = $('c'), m = $('m'), h = $('h');
  a.showPopover();
  b.showPopover();
  assert_true(a.togglePopover(true), 'nested: a stays open');
  m.showPopover();
  h.showPopover();
  c.showPopover();
  assert_false(a.togglePopover(false), 'an unrelated auto popover closed the stack');
  assert_true(m.togglePopover(true), 'manual popovers stay open');
  m.hidePopover();
  c.hidePopover();
  assert_throws_dom('NotSupportedError', function () { document.createElement('dialog').showPopover(); });
  var detached = document.createElement('dialog');
  detached.popover = 'auto';
  assert_throws_dom('InvalidStateError', function () { detached.showPopover(); });
}, 'auto, manual and hint popovers and the popover stack');

test_skip_until('html-elements-core', function () {
  var a = $('a'), c = $('c');
  var events = [];
  c.addEventListener('beforetoggle', function (e) { events.push(e.newState + ':' + (e.source && e.source.id)); });
  c.showPopover({source: a});
  assert_array_equals(events, ['open:a']);
  c.hidePopover();
  c.addEventListener('beforetoggle', function (e) { if (e.newState === 'open') e.preventDefault(); }, {once: true});
  c.showPopover();
  assert_false(c.togglePopover(false));
}, 'beforetoggle, the source option and cancellation');

test(function () {
  var d = $('h');
  assert_equals(d.getAttribute('popover'), 'hint');
  assert_false(d.open, 'the popover attribute does not open the dialog');
  d.show();
  assert_true(d.open, 'a popover dialog can still be shown as a dialog');
  d.close();
}, 'popover dialogs');
