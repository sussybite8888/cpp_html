// The effect value in the cascade (Web Animations 1 §5.4, CSS Cascade 5 §6.2 Animation origin): sampled computed
// values, fill modes, composite operations, the effect stack, commitStyles(), persist() and replacement (WPT
// web-animations/animation-model/*, interfaces/Animation/commitStyles, persist, timing-model/.../replacement).
const frame = () => new Promise((r) => requestAnimationFrame(r));
function stage(t, css) {
  const el = document.createElement('div');
  if (css) el.style.cssText = css;
  document.body.appendChild(el);
  t.add_cleanup(() => el.remove());
  return el;
}
const cs = (el, p) => getComputedStyle(el).getPropertyValue(p);

test((t) => {
  const el = stage(t, 'opacity: 0.5');
  const a = el.animate({opacity: [0, 1]}, 1000);
  a.pause();
  a.currentTime = 250;
  assert_equals(cs(el, 'opacity'), '0.25');
  a.currentTime = 750;
  assert_equals(cs(el, 'opacity'), '0.75');
  a.cancel();
  assert_equals(cs(el, 'opacity'), '0.5', 'base value after cancel');
}, 'opacity follows the current time');

test((t) => {
  const el = stage(t, 'width: 100px; color: rgb(0, 0, 0)');
  const a = el.animate({width: ['0px', '200px'], color: ['rgb(0, 0, 0)', 'rgb(200, 100, 0)'],
                        transform: ['translateX(0px)', 'translateX(100px)']}, 1000);
  a.pause();
  a.currentTime = 500;
  assert_equals(cs(el, 'width'), '100px');
  assert_equals(cs(el, 'color'), 'rgb(100, 50, 0)');
  assert_equals(cs(el, 'transform'), 'matrix(1, 0, 0, 1, 50, 0)');
  a.cancel();
}, 'lengths, colors and transforms interpolate');

test((t) => {
  const el = stage(t, 'width: 100px; height: 100px');
  const check = (from, to, expected) => {
    const a = el.animate({clipPath: [from, to]}, 1000);
    a.pause();
    a.currentTime = 500;
    assert_equals(cs(el, 'clip-path'), expected, from + ' -> ' + to);
    a.cancel();
  };
  // Optional parts are filled in before pairing (implicit `round 0`, a 50% 50% center), as Chrome does.
  check('inset(0px)', 'inset(20px round 10px)', 'inset(10px round 5px)');
  check('inset(0px 10px round 4px)', 'inset(20px)', 'inset(10px 15px round 2px)');
  check('circle(10px)', 'circle(20px at 0% 0%)', 'circle(15px at 25% 25%)');
}, 'basic shapes with and without optional parts interpolate');

test((t) => {
  const el = stage(t, 'margin-left: 10px');
  const a = el.animate({marginLeft: '110px'}, 1000);
  a.pause();
  a.currentTime = 500;
  assert_equals(cs(el, 'margin-left'), '60px', 'missing 0% keyframe: the underlying value');
  a.effect.composite = 'add';
  a.effect.setKeyframes({marginLeft: ['0px', '100px']});
  assert_equals(cs(el, 'margin-left'), '60px', 'add: underlying + 50px');
  a.cancel();
}, 'neutral keyframes and composite add');

test((t) => {
  const el = stage(t, 'opacity: 1');
  const a = el.animate({opacity: [0.2, 0.4]}, {duration: 1000, delay: 500, fill: 'none'});
  a.pause();
  a.currentTime = 100;
  assert_equals(cs(el, 'opacity'), '1', 'no backwards fill');
  a.effect.updateTiming({fill: 'backwards'});
  assert_equals(cs(el, 'opacity'), '0.2');
  a.currentTime = 2000;
  assert_equals(cs(el, 'opacity'), '1', 'no forwards fill');
  a.effect.updateTiming({fill: 'forwards'});
  assert_equals(cs(el, 'opacity'), '0.4');
  a.cancel();
}, 'fill modes');

test((t) => {
  const el = stage(t, 'margin-left: 0px');
  const a = el.animate({marginLeft: ['0px', '100px']}, 1000);
  const b = el.animate({marginLeft: ['0px', '10px']}, {duration: 1000, composite: 'add'});
  for (const x of [a, b]) { x.pause(); x.currentTime = 500; }
  assert_equals(cs(el, 'margin-left'), '55px', 'the effect stack: b adds onto a');
  b.cancel();
  assert_equals(cs(el, 'margin-left'), '50px');
  a.cancel();
}, 'effect stack in composite order');

test((t) => {
  const el = stage(t, 'visibility: hidden');
  const a = el.animate({visibility: ['hidden', 'visible']}, 1000);
  a.pause();
  a.currentTime = 100;
  assert_equals(cs(el, 'visibility'), 'visible', 'visible wins inside the interval');
  a.cancel();
  const b = el.animate({display: ['none', 'block'], zIndex: ['1', '4']}, 1000);
  b.pause();
  b.currentTime = 400;
  assert_equals(cs(el, 'z-index'), '2');
  b.currentTime = 600;
  assert_equals(cs(el, 'z-index'), '3', 'integers round');
  b.cancel();
}, 'discrete steps and integers');

test((t) => {
  const el = stage(t, 'opacity: 1');
  const a = el.animate({opacity: [0, 0.5]}, {duration: 1000, fill: 'forwards'});
  a.finish();
  a.commitStyles();
  assert_equals(el.style.opacity, '0.5');
  a.cancel();
  assert_equals(cs(el, 'opacity'), '0.5', 'committed into the inline style');
  const detached = document.createElement('div');
  const b = detached.animate({opacity: [0, 1]}, 1000);
  assert_throws_dom('InvalidStateError', () => b.commitStyles());
  b.cancel();
}, 'commitStyles');

promise_test(async (t) => {
  const el = stage(t, '');
  const a = el.animate({opacity: 0.5}, {duration: 1, fill: 'forwards'});
  const b = el.animate({opacity: 0.3}, {duration: 1, fill: 'forwards'});
  let removed = false;
  a.onremove = () => { removed = true; };
  b.persist();
  assert_equals(b.replaceState, 'persisted');
  a.finish();
  b.finish();
  await frame();
  await frame();
  assert_equals(a.replaceState, 'removed', 'a finished animation fully covered by a later one is removed');
  assert_true(removed, 'remove event');
  assert_equals(cs(el, 'opacity'), '0.3');
  assert_false(el.getAnimations().includes(a));
  b.cancel();
}, 'replacement, persist and the remove event');
