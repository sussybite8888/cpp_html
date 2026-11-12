// browser-input-focus: mouse input through the cpp_html_test hook (html_render --script-test only). Expected sequences are
// Chrome's (tests/probes/browser-input-focus).
function setupBoxes() {
  document.body.style.margin = '0';
  document.body.innerHTML = '<div id=a style="position:absolute;left:10px;top:10px;width:100px;height:100px">' +
    '<div id=b style="margin:20px;width:40px;height:40px"></div></div>' +
    '<div id=c style="position:absolute;left:200px;top:10px;width:100px;height:100px"></div>';
  document.body.offsetTop;
}
function recorder(types, target) {
  const log = [];
  const fn = (e) => log.push((e.target.id || e.target.nodeName.toLowerCase()) + ' ' + e.type);
  for (const t of types) (target || window).addEventListener(t, fn, true);
  log.stop = () => { for (const t of types) (target || window).removeEventListener(t, fn, true); };
  return log;
}

test(() => {
  assert_equals(typeof cpp_html_test, 'object');
  assert_equals(typeof cpp_html_test.click, 'function');
}, 'the test hook exists in script tests');

test(() => {
  setupBoxes();
  cpp_html_test.mouseLeave();
  const log = recorder(['pointerover', 'pointerdown', 'pointerup', 'mouseover', 'mousedown', 'mouseup', 'click', 'pointermove', 'mousemove']);
  cpp_html_test.click(50, 50);
  log.stop();
  assert_equals(log.join(','), 'b pointerover,b mouseover,b pointermove,b mousemove,b pointerdown,b mousedown,' +
    'b pointerup,b mouseup,b click');
}, 'a click is over, move, down, up and click, pointer events first');

test(() => {
  setupBoxes();
  let ev;
  b.addEventListener('click', (e) => { ev = e; }, {once: true});
  cpp_html_test.click(50, 52);
  assert_true(ev instanceof PointerEvent, 'click is a PointerEvent');
  assert_true(ev.isTrusted);
  assert_equals(ev.pointerType, 'mouse');
  assert_equals(ev.pointerId, 1);
  assert_true(ev.isPrimary);
  assert_equals(ev.detail, 1);
  assert_equals(ev.button, 0);
  assert_equals(ev.buttons, 0);
  assert_equals(ev.clientX, 50);
  assert_equals(ev.clientY, 52);
  assert_equals(ev.offsetX, 20);
  assert_equals(ev.offsetY, 22);
  assert_true(ev.bubbles && ev.cancelable && ev.composed);
  assert_equals(ev.view, window);
}, 'click event attributes');

test(() => {
  setupBoxes();
  const log = recorder(['click', 'dblclick', 'auxclick', 'contextmenu', 'mousedown']);
  cpp_html_test.dblclick(50, 50);
  cpp_html_test.click(50, 50, 2);
  cpp_html_test.click(50, 50, 1);
  log.stop();
  assert_equals(log.join(','), 'b mousedown,b click,b mousedown,b click,b dblclick,b mousedown,b contextmenu,b auxclick,' +
    'b mousedown,b auxclick');
}, 'dblclick, contextmenu and auxclick');

test(() => {
  setupBoxes();
  const log = [];
  for (const id of ['a', 'b']) {
    for (const t of ['mouseenter', 'mouseleave', 'pointerenter', 'pointerleave'])
      document.getElementById(id).addEventListener(t, (e) => log.push(id + ' ' + e.type));
  }
  cpp_html_test.mouseMove(250, 50);
  cpp_html_test.mouseMove(50, 50);
  cpp_html_test.mouseMove(250, 50);
  assert_equals(log.join(','), 'a pointerenter,b pointerenter,a mouseenter,b mouseenter,b pointerleave,a pointerleave,' +
    'b mouseleave,a mouseleave');
}, 'enter and leave run parent first and child first');

test(() => {
  setupBoxes();
  cpp_html_test.mouseMove(50, 50);
  // about:blank is in quirks mode, where a bare :hover or :active matches links only (the hover quirk): a type selector.
  assert_true(b.matches('div:hover'));
  assert_true(a.matches('div:hover'));
  assert_true(document.body.matches('body:hover'));
  assert_false(c.matches('div:hover'));
  cpp_html_test.mouseDown(50, 50);
  assert_true(b.matches('div:active') && a.matches('div:active'));
  cpp_html_test.mouseUp(50, 50);
  assert_false(b.matches('div:active'));
  cpp_html_test.mouseMove(250, 50);
  assert_false(b.matches('div:hover'));
  assert_true(c.matches('div:hover'));
}, ':hover and :active chains');

test(() => {
  setupBoxes();
  const log = recorder(['gotpointercapture', 'lostpointercapture', 'pointermove', 'pointerup', 'click']);
  c.addEventListener('pointerdown', (e) => {
    c.setPointerCapture(e.pointerId);
    assert_true(c.hasPointerCapture(e.pointerId));
  }, {once: true});
  cpp_html_test.mouseMove(250, 50);
  log.length = 0;
  cpp_html_test.mouseDown(250, 50);
  cpp_html_test.mouseMove(50, 50, 1);
  cpp_html_test.mouseUp(50, 50);
  log.stop();
  assert_equals(log.join(','), 'c gotpointercapture,c pointermove,c pointerup,c lostpointercapture,c click');
  assert_false(c.hasPointerCapture(1));
}, 'pointer capture retargets the pointer and mouse events until the release');

test(() => {
  setupBoxes();
  assert_throws_dom('NotFoundError', () => c.setPointerCapture(42));
  assert_throws_dom('NotFoundError', () => c.releasePointerCapture(42));
  assert_throws_dom('InvalidStateError', () => document.createElement('div').setPointerCapture(1));
  c.setPointerCapture(1);  // no button is held: nothing happens
  assert_false(c.hasPointerCapture(1));
  assert_throws_js(TypeError, () => Element.prototype.setPointerCapture.call({}, 1));
}, 'pointer capture errors');

test(() => {
  setupBoxes();
  b.addEventListener('pointerdown', (e) => e.preventDefault(), {once: true});
  const log = recorder(['mousedown', 'mouseup', 'click']);
  cpp_html_test.click(50, 50);
  log.stop();
  assert_equals(log.join(','), 'b click');
}, 'a cancelled pointerdown suppresses the mouse events but not click');

test(() => {
  document.body.innerHTML = '<div style="height:5000px"></div>';
  document.body.offsetTop;
  scrollTo(0, 0);
  let ev;
  addEventListener('wheel', (e) => { ev = e; }, {once: true});
  cpp_html_test.wheel(50, 50, 0, 100);
  assert_true(ev instanceof WheelEvent);
  assert_equals(ev.deltaY, 100);
  assert_equals(ev.deltaMode, 0);
  assert_false(ev.cancelable, 'a passive Window listener: dispatched after the scroll');
  assert_equals(scrollY, 100);
  scrollTo(0, 0);
}, 'wheel events and wheel scrolling');

test(() => {
  setupBoxes();
  let ok = false;
  b.addEventListener('mousedown', () => { ok = navigator.userActivation.isActive; }, {once: true});
  cpp_html_test.click(50, 50);
  assert_true(ok, 'the activation is notified before the event');
  assert_true(navigator.userActivation.hasBeenActive);
}, 'mousedown is an activation-triggering input event');
