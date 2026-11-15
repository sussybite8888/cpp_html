// CSS Transitions 1/2: before/after-change styles, CSSTransition objects, transition events, reversing, interruption,
// transition-behavior: allow-discrete and @starting-style (WPT css/css-transitions/CSSTransition-*, event-dispatch,
// starting-style-*, transition-behavior).
const frame = () => new Promise((r) => requestAnimationFrame(r));
const frames = async (n) => { for (let i = 0; i < n; i++) await frame(); };
function stage(t, css) {
  const el = document.createElement('div');
  el.style.cssText = css;
  document.body.appendChild(el);
  t.add_cleanup(() => el.remove());
  getComputedStyle(el).opacity;
  return el;
}
const cs = (el, p) => getComputedStyle(el).getPropertyValue(p);

promise_test(async (t) => {
  const el = stage(t, 'opacity: 1; transition: opacity 1s linear');
  el.style.opacity = '0';
  getComputedStyle(el).opacity;
  const list = el.getAnimations();
  assert_equals(list.length, 1);
  const tr = list[0];
  assert_true(tr instanceof CSSTransition);
  assert_equals(tr.transitionProperty, 'opacity');
  assert_equals(tr.effect.getTiming().fill, 'backwards');
  tr.currentTime = 250;
  assert_equals(cs(el, 'opacity'), '0.75');
  tr.finish();
  await frame();
  assert_equals(cs(el, 'opacity'), '0');
  assert_equals(el.getAnimations().length, 0, 'finished transitions are gone');
}, 'a transition runs from the before-change to the after-change value');

promise_test(async (t) => {
  const el = stage(t, 'margin-left: 0px; transition: margin-left 100ms linear');
  const events = [];
  for (const type of ['transitionrun', 'transitionstart', 'transitionend', 'transitioncancel'])
    el.addEventListener(type, (e) => events.push(e));
  el.style.marginLeft = '100px';
  getComputedStyle(el).marginLeft;
  const tr = el.getAnimations()[0];
  await tr.ready;
  await frame();
  assert_equals(events.map(e => e.type).join(), 'transitionrun,transitionstart');
  assert_true(events[0] instanceof TransitionEvent);
  assert_equals(events[0].propertyName, 'margin-left');
  assert_equals(events[0].animation, tr);
  tr.finish();
  await frame();
  assert_equals(events.map(e => e.type).join(), 'transitionrun,transitionstart,transitionend');
  assert_approx_equals(events[2].elapsedTime, 0.1, 1e-9);
  events.length = 0;
  el.style.marginLeft = '0px';
  getComputedStyle(el).marginLeft;
  el.style.transition = 'none';
  getComputedStyle(el).marginLeft;
  await frame();
  assert_equals(events.map(e => e.type).join(), 'transitionrun,transitioncancel', 'transition-property none cancels');
}, 'transition events');

test((t) => {
  const el = stage(t, 'width: 0px; transition: width 1000ms linear');
  el.style.width = '100px';
  getComputedStyle(el).width;
  const first = el.getAnimations()[0];
  first.currentTime = 400;
  assert_equals(cs(el, 'width'), '40px');
  el.style.width = '0px';
  getComputedStyle(el).width;
  const second = el.getAnimations()[0];
  assert_not_equals(second, first);
  assert_equals(first.playState, 'idle', 'the running transition is replaced');
  assert_approx_equals(second.effect.getTiming().duration, 400, 1, 'reversing shortens the duration');
  assert_equals(cs(el, 'width'), '40px', 'starts from the current value');
}, 'reversing a transition');

test((t) => {
  const el = stage(t, 'width: 0px; transition: width 1s linear, height 1s linear 0.5s; height: 0px');
  el.style.width = '10px';
  el.style.height = '10px';
  getComputedStyle(el).width;
  const list = el.getAnimations();
  assert_array_equals(list.map(a => a.transitionProperty), ['height', 'width'], 'composite order: property name');
  el.style.transition = 'all 1s';
  el.style.color = 'red';
  getComputedStyle(el).color;
  assert_true(el.getAnimations().some(a => a.transitionProperty === 'color'), 'all');
}, 'transition-property lists');

test((t) => {
  const el = stage(t, 'display: block; transition: display 1s allow-discrete, opacity 1s; opacity: 1');
  el.style.display = 'none';
  el.style.opacity = '0';
  getComputedStyle(el).display;
  const tr = el.getAnimations().find(a => a.transitionProperty === 'display');
  assert_true(!!tr, 'allow-discrete transitions display');
  tr.currentTime = 500;
  assert_equals(cs(el, 'display'), 'block', 'display stays visible during the transition');
  const el2 = stage(t, 'visibility: visible; transition: visibility 1s');
  el2.style.visibility = 'hidden';
  getComputedStyle(el2).visibility;
  assert_equals(el2.getAnimations().length, 1, 'visibility interpolates');
  const el3 = stage(t, 'float: left; transition: float 1s');
  el3.style.cssFloat = 'right';
  getComputedStyle(el3).cssFloat;
  assert_equals(el3.getAnimations().length, 0, 'discrete properties need allow-discrete');
}, 'transition-behavior');

test((t) => {
  const style = document.createElement('style');
  style.textContent = '.enter { opacity: 1; transition: opacity 1s linear } @starting-style { .enter { opacity: 0 } }';
  document.head.appendChild(style);
  t.add_cleanup(() => style.remove());
  const el = document.createElement('div');
  el.className = 'enter';
  document.body.appendChild(el);
  t.add_cleanup(() => el.remove());
  getComputedStyle(el).opacity;
  const list = el.getAnimations();
  assert_equals(list.length, 1, '@starting-style is the before-change style of a new box');
  list[0].currentTime = 500;
  assert_equals(cs(el, 'opacity'), '0.5');
}, '@starting-style');

test((t) => {
  const el = stage(t, 'opacity: 1; transition: opacity 1s linear');
  el.style.opacity = '0';
  assert_equals(cs(el, 'opacity'), '1', 'the style update that starts the transition applies its start');
  assert_equals(el.getAnimations().length, 1);
}, 'a transition applies in the style change event that starts it');
