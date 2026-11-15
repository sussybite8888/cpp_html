// CSS Animations 1/2: animation-* lists create CSSAnimation objects from @keyframes (per tree scope), their timing and
// play state follow the properties until script overrides them, events (animationstart / iteration / end / cancel)
// and getAnimations() order (WPT css/css-animations/CSSAnimation-*, event-dispatch, Element-getAnimations).
const frame = () => new Promise((r) => requestAnimationFrame(r));
const frames = async (n) => { for (let i = 0; i < n; i++) await frame(); };
const style = document.createElement('style');
style.textContent = `
  @keyframes fade { from { opacity: 0 } to { opacity: 1 } }
  @keyframes slide { 0% { margin-left: 0px } 50% { margin-left: 100px; animation-timing-function: steps(1) } 100% { margin-left: 200px } }
  @keyframes grow { to { width: 300px } }
  .fade { animation: fade 1s linear }
  .two { animation: fade 1s linear, slide 2s linear 0.5s }
  .grow { width: 100px; animation: grow 1s linear forwards }
  .paused { animation: fade 1s linear paused }
`;
document.head.appendChild(style);
function stage(t, cls) {
  const el = document.createElement('div');
  el.className = cls;
  document.body.appendChild(el);
  t.add_cleanup(() => el.remove());
  return el;
}
const cs = (el, p) => getComputedStyle(el).getPropertyValue(p);

test((t) => {
  const el = stage(t, 'fade');
  const list = el.getAnimations();
  assert_equals(list.length, 1);
  const a = list[0];
  assert_true(a instanceof CSSAnimation);
  assert_equals(a.animationName, 'fade');
  assert_equals(a.effect.target, el);
  assert_equals(a.effect.getTiming().duration, 1000);
  assert_equals(a.effect.getTiming().easing, 'linear', 'the effect easing is linear; the timing function is per keyframe');
  a.currentTime = 250;
  assert_equals(cs(el, 'opacity'), '0.25');
}, 'a CSSAnimation per animation-name');

test((t) => {
  const el = stage(t, 'two');
  const list = el.getAnimations();
  assert_array_equals(list.map(a => a.animationName), ['fade', 'slide'], 'animation-name order');
  const slide = list[1];
  slide.currentTime = 500 + 500;   // 25% of the 2s duration after the 0.5s delay
  assert_equals(cs(el, 'margin-left'), '50px');
  slide.currentTime = 500 + 1200;  // inside the steps(1) interval
  assert_equals(cs(el, 'margin-left'), '100px');
  el.className = 'fade';
  const after = el.getAnimations();
  assert_equals(after.length, 1);
  assert_equals(after[0], list[0], 'the fade animation is kept');
  assert_equals(slide.playState, 'idle', 'removed names are cancelled');
}, 'several animations, keyframe easing, and updates');

test((t) => {
  const el = stage(t, 'grow');
  const a = el.getAnimations()[0];
  a.currentTime = 500;
  assert_equals(cs(el, 'width'), '200px', 'from the underlying 100px to 300px');
  a.finish();
  assert_equals(cs(el, 'width'), '300px', 'fill forwards');
}, 'implicit from keyframe and fill-mode');

promise_test(async (t) => {
  const el = stage(t, 'paused');
  const a = el.getAnimations()[0];
  assert_equals(a.playState, 'paused');
  el.style.animationPlayState = 'running';
  getComputedStyle(el).opacity;
  assert_equals(a.playState, 'running');
  a.pause();
  el.style.animationPlayState = 'running';
  el.style.animationDuration = '2s';
  getComputedStyle(el).opacity;
  assert_equals(a.playState, 'paused', 'pause() overrides animation-play-state');
  assert_equals(a.effect.getTiming().duration, 2000, 'timing still follows the properties');
  a.effect.updateTiming({duration: 500});
  el.style.animationDuration = '3s';
  getComputedStyle(el).opacity;
  assert_equals(a.effect.getTiming().duration, 500, 'updateTiming overrides the properties');
}, 'play state and timing overrides');

promise_test(async (t) => {
  const el = stage(t, '');
  const events = [];
  for (const type of ['animationstart', 'animationiteration', 'animationend', 'animationcancel'])
    el.addEventListener(type, (e) => events.push(e));
  el.style.animation = 'fade 100ms linear 2';
  const a = el.getAnimations()[0];
  await a.ready;
  await frame();
  assert_equals(events.map(e => e.type).join(), 'animationstart');
  const start = events[0];
  assert_true(start instanceof AnimationEvent);
  assert_equals(start.animationName, 'fade');
  assert_equals(start.elapsedTime, 0);
  assert_true(start.bubbles);
  assert_equals(start.animation, a);
  a.currentTime = 150;
  await frame();
  assert_equals(events.map(e => e.type).join(), 'animationstart,animationiteration');
  assert_approx_equals(events[1].elapsedTime, 0.1, 1e-9);
  a.finish();
  await frame();
  assert_equals(events.map(e => e.type).join(), 'animationstart,animationiteration,animationend');
  assert_approx_equals(events[2].elapsedTime, 0.2, 1e-9);
  el.style.animation = 'fade 1s';
  const b = el.getAnimations()[0];
  await b.ready;
  await frame();
  events.length = 0;
  el.style.animation = 'none';
  getComputedStyle(el).opacity;
  await frame();
  assert_equals(events.map(e => e.type).join(), 'animationcancel');
}, 'animation events');

test((t) => {
  const host = stage(t, '');
  const shadow = host.attachShadow({mode: 'open'});
  shadow.innerHTML = '<style>@keyframes inner { to { opacity: 0.5 } } div { animation: inner 1s } p { animation: fade 1s }</style><div></div><p></p>';
  const inner = shadow.querySelector('div').getAnimations();
  assert_equals(inner.length, 1, 'shadow-tree @keyframes');
  const outer = shadow.querySelector('p').getAnimations();
  assert_equals(outer.length, 1, 'document @keyframes reach shadow trees');
  host.style.animation = 'inner 1s';
  assert_equals(host.getAnimations().length, 0, 'shadow-tree @keyframes do not leak out');
}, '@keyframes lookup per tree scope');

test((t) => {
  const el = stage(t, 'fade');
  const a = el.getAnimations()[0];
  el.style.display = 'none';
  getComputedStyle(el).opacity;
  assert_equals(a.playState, 'idle', 'display: none cancels');
}, 'display none cancels CSS animations');

test((t) => {
  const el = stage(t, '');
  el.style.opacity = '1';
  assert_equals(cs(el, 'opacity'), '1');
  el.className = 'fade';
  assert_equals(cs(el, 'opacity'), '0', 'the style update that creates the animation applies its first keyframe');
}, 'a CSS animation applies in the style change event that creates it');
