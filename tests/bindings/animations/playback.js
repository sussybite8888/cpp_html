// Web Animations 1 §4.4 the Animation timing model through the API: play, pause, finish, cancel, reverse, playback
// rate, current and start times, pending tasks and the ready / finished promises, finish and cancel events (WPT
// web-animations/timing-model/animations/*, interfaces/Animation/*).
const target = document.createElement('div');
document.body.appendChild(target);
const frame = () => new Promise((r) => requestAnimationFrame(r));
const frames = async (n) => { for (let i = 0; i < n; i++) await frame(); };

promise_test(async () => {
  const a = target.animate({opacity: [0, 1]}, 1000);
  assert_true(a.pending, 'play-pending');
  assert_equals(a.playState, 'running');
  assert_equals(a.startTime, null);
  assert_equals(a.currentTime, 0);
  assert_equals(a.timeline, document.timeline);
  const ready = await a.ready;
  assert_equals(ready, a, 'ready resolves with the animation');
  assert_false(a.pending);
  assert_equals(typeof a.startTime, 'number');
  assert_approx_equals(a.currentTime, document.timeline.currentTime - a.startTime, 1e-6);
  a.cancel();
}, 'play: pending until the next frame, then a start time');

promise_test(async () => {
  const a = target.animate({opacity: [0, 1]}, 1000);
  a.pause();
  assert_true(a.pending);
  assert_equals(a.playState, 'paused');
  await a.ready;
  assert_equals(a.startTime, null);
  const held = a.currentTime;
  await frames(3);
  assert_equals(a.currentTime, held, 'held while paused');
  a.play();
  assert_equals(a.playState, 'running');
  await a.ready;
  await frame();
  assert_greater_than(a.currentTime, held);
  a.cancel();
}, 'pause holds the current time; play resumes');

promise_test(async () => {
  const a = target.animate({opacity: [0, 1]}, 1000);
  a.currentTime = 500;
  assert_equals(a.currentTime, 500);
  a.finish();
  assert_equals(a.playState, 'finished');
  assert_equals(a.currentTime, 1000);
  const fin = await a.finished;
  assert_equals(fin, a);
  a.currentTime = 200;
  assert_equals(a.playState, 'running');
  const b = target.animate(null, {duration: 100, iterations: Infinity});
  assert_throws_dom('InvalidStateError', () => b.finish());
  b.playbackRate = 0;
  assert_throws_dom('InvalidStateError', () => b.finish());
  b.cancel();
  a.cancel();
}, 'finish and the finished promise');

promise_test(async () => {
  const a = target.animate({opacity: [0, 1]}, 1000);
  const ready = a.ready;
  const finished = a.finished;
  let cancelEvent = null;
  a.oncancel = (e) => { cancelEvent = e; };
  a.cancel();
  assert_equals(a.playState, 'idle');
  assert_equals(a.currentTime, null);
  assert_equals(a.startTime, null);
  let readyRejected = null;
  await ready.catch((e) => { readyRejected = e.name; });
  assert_equals(readyRejected, 'AbortError', 'the pending ready promise rejects');
  let rejected = false;
  await finished.catch((e) => { rejected = e.name; });
  assert_equals(rejected, 'AbortError');
  assert_not_equals(a.finished, finished, 'a new finished promise');
  await frames(2);
  assert_true(cancelEvent instanceof AnimationPlaybackEvent, 'cancel event');
  assert_equals(cancelEvent.currentTime, null);
}, 'cancel rejects the promises and fires cancel');

promise_test(async () => {
  const a = target.animate({opacity: [0, 1]}, 100);
  let finishEvent = null;
  a.addEventListener('finish', (e) => { finishEvent = e; });
  await a.ready;
  a.currentTime = 99;
  await frames(3);
  assert_equals(a.playState, 'finished');
  assert_true(finishEvent instanceof AnimationPlaybackEvent);
  assert_equals(finishEvent.currentTime, 100);
  assert_equals(typeof finishEvent.timelineTime, 'number');
  assert_true(finishEvent.isTrusted);
}, 'finish event');

promise_test(async () => {
  const a = target.animate({opacity: [0, 1]}, 1000);
  await a.ready;
  a.currentTime = 400;
  a.reverse();
  assert_equals(a.playbackRate, 1, 'pending playback rate');
  await a.ready;
  assert_equals(a.playbackRate, -1);
  assert_approx_equals(a.currentTime, 400, 50);
  a.updatePlaybackRate(2);
  await a.ready;
  assert_equals(a.playbackRate, 2);
  a.playbackRate = 0.5;
  assert_equals(a.playbackRate, 0.5);
  a.cancel();
  const idle = new Animation(new KeyframeEffect(target, null, 100), null);
  assert_throws_dom('InvalidStateError', () => idle.reverse());
}, 'reverse, updatePlaybackRate and playbackRate');

test(() => {
  const a = new Animation(new KeyframeEffect(target, null, 1000), document.timeline);
  a.startTime = document.timeline.currentTime - 300;
  assert_equals(a.playState, 'running');
  assert_approx_equals(a.currentTime, 300, 1e-6);
  a.startTime = null;
  assert_equals(a.playState, 'paused');
  assert_approx_equals(a.currentTime, 300, 1e-6);
  assert_throws_js(TypeError, () => { a.currentTime = null; });
  a.cancel();
  a.currentTime = 10;
  assert_equals(a.playState, 'paused');
  a.cancel();
}, 'startTime and currentTime setters');

test(() => {
  const a = new Animation(new KeyframeEffect(target, null, 1000), document.timeline);
  assert_equals(a.overallProgress, null);
  a.currentTime = 250;
  assert_equals(a.overallProgress, 0.25);
  a.id = 'x';
  assert_equals(a.id, 'x');
  const e2 = new KeyframeEffect(target, null, 10);
  a.effect = e2;
  assert_equals(a.effect, e2);
  const b = new Animation(e2, document.timeline);
  assert_equals(a.effect, null, 'an effect belongs to one animation');
  assert_equals(b.effect, e2);
  a.timeline = null;
  assert_equals(a.timeline, null);
  b.cancel();
}, 'effect, timeline, id and overallProgress');

promise_test(async () => {
  const a = target.animate({opacity: [0, 1]}, {duration: 1000, id: 'named'});
  assert_equals(a.id, 'named');
  assert_true(target.getAnimations().includes(a));
  assert_true(document.getAnimations().includes(a));
  a.finish();
  await frame();
  assert_false(target.getAnimations().includes(a), 'finished without fill: not relevant');
  const b = target.animate({opacity: [0, 1]}, {duration: 10, fill: 'forwards'});
  b.finish();
  assert_true(target.getAnimations().includes(b), 'filling forwards stays relevant');
  b.cancel();
  const child = document.createElement('span');
  target.appendChild(child);
  const c = child.animate(null, 1000);
  assert_false(target.getAnimations().includes(c));
  assert_true(target.getAnimations({subtree: true}).includes(c));
  c.cancel();
  child.remove();
}, 'getAnimations');

promise_test(async () => {
  // Timeline-less animations run their pending tasks as soon as a timeline is set.
  const a = new Animation(new KeyframeEffect(target, null, 1000), null);
  a.play();
  assert_true(a.pending);
  a.timeline = document.timeline;
  await a.ready;
  assert_false(a.pending);
  a.cancel();
}, 'play without a timeline stays pending');
