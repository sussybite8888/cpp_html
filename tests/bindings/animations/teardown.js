// Teardown with queued, undispatched animation events (regression: the process hung at exit). A cancelled CSS
// transition whose animation has a JS wrapper queues a transitioncancel event that holds a count on that wrapper
// (dom::ForeignRef); the document is torn down before the next frame dispatches it. The runner fails on the
// watchdog exit if teardown hangs.
test(() => {
  const el = document.createElement('div');
  el.style.transition = 'opacity 1s linear';
  document.body.appendChild(el);
  assert_equals(getComputedStyle(el).opacity, '1');
  el.style.opacity = '0';
  const a = el.getAnimations()[0];
  assert_true(a instanceof CSSTransition);
  a.cancel();
  assert_equals(a.playState, 'idle');
}, 'a cancelled CSS transition with a queued event at teardown');

test(() => {
  const s = document.createElement('style');
  s.textContent = '@keyframes tdfade { from { opacity: 0 } to { opacity: 1 } }';
  document.head.appendChild(s);
  const el = document.createElement('div');
  el.style.animation = 'tdfade 1s linear';
  document.body.appendChild(el);
  const a = el.getAnimations()[0];
  assert_true(a instanceof CSSAnimation);
  a.cancel();
  assert_equals(a.playState, 'idle');
}, 'a cancelled CSS animation with a queued event at teardown');
