// Web Animations 1 §6 / Web Animations 2 / Scroll-driven Animations 1 / CSS Animations 2 / CSS Transitions 2: the
// interface objects, their prototype chains, constructors and the members Chrome exposes (WPT web-animations/interfaces).
test(() => {
  for (const name of ['Animation', 'AnimationEffect', 'KeyframeEffect', 'AnimationTimeline', 'DocumentTimeline',
                      'ScrollTimeline', 'ViewTimeline', 'CSSAnimation', 'CSSTransition', 'AnimationPlaybackEvent']) {
    assert_equals(typeof window[name], 'function', name);
  }
  assert_equals(Object.getPrototypeOf(KeyframeEffect.prototype), AnimationEffect.prototype);
  assert_equals(Object.getPrototypeOf(DocumentTimeline.prototype), AnimationTimeline.prototype);
  assert_equals(Object.getPrototypeOf(ViewTimeline.prototype), ScrollTimeline.prototype);
  assert_equals(Object.getPrototypeOf(ScrollTimeline.prototype), AnimationTimeline.prototype);
  assert_equals(Object.getPrototypeOf(CSSAnimation.prototype), Animation.prototype);
  assert_equals(Object.getPrototypeOf(CSSTransition.prototype), Animation.prototype);
  assert_equals(Object.getPrototypeOf(Animation.prototype), EventTarget.prototype);
  assert_equals(typeof window.GroupEffect, 'undefined', 'not shipped');
  assert_false('trigger' in Animation.prototype);
  assert_false('iterationComposite' in KeyframeEffect.prototype);
  assert_false('play' in AnimationTimeline.prototype);
  for (const m of ['cancel', 'commitStyles', 'currentTime', 'effect', 'finish', 'finished', 'id', 'oncancel', 'onfinish',
                   'onremove', 'overallProgress', 'pause', 'pending', 'persist', 'play', 'playState', 'playbackRate',
                   'ready', 'replaceState', 'reverse', 'startTime', 'timeline', 'updatePlaybackRate']) {
    assert_true(m in Animation.prototype, m);
  }
  assert_true('animate' in Element.prototype);
  assert_true('getAnimations' in Element.prototype);
  assert_true('getAnimations' in Document.prototype);
  assert_true('getAnimations' in ShadowRoot.prototype);
  assert_true('timeline' in Document.prototype);
}, 'interface objects and prototype chains');

test(() => {
  assert_true(document.timeline instanceof DocumentTimeline);
  assert_equals(document.timeline, document.timeline, 'same object');
  assert_equals(typeof document.timeline.currentTime, 'number');
  assert_equals(document.timeline.duration, null);
  const t = new DocumentTimeline({originTime: 100});
  assert_approx_equals(t.currentTime, document.timeline.currentTime - 100, 0.001);
  assert_throws_js(TypeError, () => DocumentTimeline());
  const blank = document.implementation.createHTMLDocument('');
  assert_true(blank.timeline instanceof DocumentTimeline);
  assert_equals(blank.timeline.currentTime, null, 'a document without a browsing context has an inactive timeline');
}, 'document.timeline and new DocumentTimeline');

test(() => {
  const a = new Animation();
  assert_equals(a.effect, null);
  assert_equals(a.timeline, document.timeline, 'absent timeline is the document timeline');
  assert_equals(a.playState, 'idle');
  assert_equals(a.currentTime, null);
  assert_equals(a.startTime, null);
  assert_equals(a.playbackRate, 1);
  assert_equals(a.id, '');
  assert_equals(a.replaceState, 'active');
  assert_false(a.pending);
  const b = new Animation(null, null);
  assert_equals(b.timeline, null, 'explicit null timeline');
  const effect = new KeyframeEffect(null, {opacity: [0, 1]}, 1000);
  const c = new Animation(effect, document.timeline);
  assert_equals(c.effect, effect);
  assert_throws_js(TypeError, () => new Animation({}));
  assert_throws_js(TypeError, () => new Animation(null, {}));
  assert_throws_js(TypeError, () => Animation());
  assert_equals(Object.prototype.toString.call(c), '[object Animation]');
}, 'new Animation(effect, timeline)');

test(() => {
  const e = new AnimationPlaybackEvent('finish', {currentTime: 5, timelineTime: 7});
  assert_equals(e.type, 'finish');
  assert_equals(e.currentTime, 5);
  assert_equals(e.timelineTime, 7);
  assert_false(e.isTrusted);
  const f = new AnimationPlaybackEvent('cancel');
  assert_equals(f.currentTime, null);
  assert_equals(f.timelineTime, null);
}, 'AnimationPlaybackEvent');

test(() => {
  const host = document.createElement('div');
  const shadow = host.attachShadow({mode: 'open'});
  assert_array_equals(shadow.getAnimations(), []);
  assert_throws_js(TypeError, () => Document.prototype.getAnimations.call({}));
}, 'ShadowRoot.getAnimations');
