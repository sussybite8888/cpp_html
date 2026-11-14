// Web Animations 1 §6.5 AnimationEffect: getTiming(), getComputedTiming(), updateTiming() and the timing model
// (§4.8-§4.10: phases, active duration, iterations, directions, easing) (WPT web-animations/interfaces/AnimationEffect,
// timing-model/animation-effects).
const target = document.createElement('div');
document.body.appendChild(target);

test(() => {
  const e = new KeyframeEffect(target, {opacity: [0, 1]}, 1000);
  assert_equals(JSON.stringify(e.getTiming()),
                '{"delay":0,"direction":"normal","duration":1000,"easing":"linear","endDelay":0,"fill":"auto","iterationStart":0,"iterations":1}');
  const d = new KeyframeEffect(target, {opacity: [0, 1]});
  assert_equals(d.getTiming().duration, 'auto');
  assert_equals(d.getComputedTiming().duration, 0);
}, 'getTiming defaults');

test(() => {
  const a = target.animate({opacity: [0, 1]}, 1000);
  a.pause();
  a.currentTime = 250;
  const c = a.effect.getComputedTiming();
  assert_equals(c.localTime, 250);
  assert_equals(c.progress, 0.25);
  assert_equals(c.currentIteration, 0);
  assert_equals(c.activeDuration, 1000);
  assert_equals(c.endTime, 1000);
  assert_equals(c.fill, 'none');
  a.cancel();
  const idle = a.effect.getComputedTiming();
  assert_equals(idle.localTime, null);
  assert_equals(idle.progress, null);
  assert_equals(idle.currentIteration, null);
}, 'getComputedTiming');

test(() => {
  const a = target.animate(null, {duration: 100, iterations: 3, direction: 'alternate', delay: 50, endDelay: 20, fill: 'both'});
  a.pause();
  const at = (t) => { a.currentTime = t; return a.effect.getComputedTiming(); };
  assert_equals(at(0).progress, 0, 'before phase fills backwards');
  assert_equals(at(0).currentIteration, 0);
  assert_equals(at(100).progress, 0.5);
  assert_equals(at(200).progress, 0.5, 'second iteration runs backwards');
  assert_equals(at(200).currentIteration, 1);
  assert_equals(at(350).progress, 1, 'after phase: the end of the last (forwards) iteration');
  assert_equals(at(350).currentIteration, 2);
  assert_equals(at(350).endTime, 370);
  a.effect.updateTiming({fill: 'none'});
  assert_equals(at(360).progress, null);
  a.effect.updateTiming({iterations: Infinity});
  assert_equals(a.effect.getComputedTiming().activeDuration, Infinity);
  a.cancel();
}, 'phases, iterations and directions');

test(() => {
  const a = target.animate(null, {duration: 100, easing: 'steps(2)'});
  a.pause();
  a.currentTime = 40;
  assert_equals(a.effect.getComputedTiming().progress, 0);
  a.currentTime = 60;
  assert_equals(a.effect.getComputedTiming().progress, 0.5);
  a.effect.updateTiming({easing: 'cubic-bezier(0, 0, 1, 1)'});
  assert_approx_equals(a.effect.getComputedTiming().progress, 0.6, 1e-6);
  a.effect.updateTiming({iterationStart: 0.5, iterations: 1});
  a.currentTime = 0;
  assert_approx_equals(a.effect.getComputedTiming().progress, 0.5, 1e-6);
  a.cancel();
}, 'effect easing and iterationStart');

test(() => {
  const e = new KeyframeEffect(target, null, 100);
  assert_throws_js(TypeError, () => e.updateTiming({duration: -5}));
  assert_throws_js(TypeError, () => e.updateTiming({iterations: NaN}));
  assert_throws_js(TypeError, () => e.updateTiming({easing: ''}));
  assert_throws_js(TypeError, () => e.updateTiming({direction: 'up'}));
  assert_equals(e.getTiming().duration, 100, 'nothing changed');
  e.updateTiming({duration: 'auto'});
  assert_equals(e.getTiming().duration, 'auto');
  e.updateTiming();
  e.updateTiming({});
}, 'updateTiming validation');
