// Animations of pseudo-elements: Element.animate(..., {pseudoElement}), CSS animations and transitions on ::before /
// ::after (Web Animations 1 §6.6 pseudoElement, CSS Animations 2 §3, CSS Transitions 2 §3; WPT
// web-animations/interfaces/KeyframeEffect/target.html, css-animations/CSSAnimation-pseudo*, Element-getAnimations).
// CSS animations, transitions and the sampled effect stack are keyed per (element, pseudo-element): the resolver
// samples them for pseudo-element styles and StyleEngine::updatePseudoStyles runs the recalc hook for each.
// Expected values come from Chrome.
document.getAnimations();
const style = document.createElement('style');
style.textContent = `
  @keyframes pfade { from { opacity: 0 } to { opacity: 0.5 } }
  .pb::before { content: 'x'; animation: pfade 1s linear paused }
  .pt::after { content: 'y'; opacity: 1; transition: opacity 1s linear }
  .pt.go::after { opacity: 0 }
`;
document.head.appendChild(style);
function stage(t, cls) {
  const el = document.createElement('div');
  if (cls) el.className = cls;
  document.body.appendChild(el);
  t.add_cleanup(() => el.remove());
  return el;
}
const pcs = (el, pseudo, p) => getComputedStyle(el, pseudo).getPropertyValue(p);

test((t) => {
  const el = stage(t, '');
  el.style.opacity = '1';
  const a = el.animate({opacity: [0.2, 0.2]}, {duration: 100000, pseudoElement: '::before'});
  t.add_cleanup(() => a.cancel());
  assert_equals(a.effect.pseudoElement, '::before');
  assert_equals(a.effect.target, el);
  assert_equals(getComputedStyle(el).opacity, '1', 'the element itself is not animated');
  assert_equals(el.getAnimations().length, 0, 'getAnimations() without subtree leaves pseudo-elements out');
  assert_equals(el.getAnimations({subtree: true}).length, 1, 'subtree includes the pseudo-element animation');
  a.effect.pseudoElement = null;
  assert_equals(getComputedStyle(el).opacity, '0.2', 'retargeted to the element');
  a.effect.pseudoElement = '::after';
  assert_equals(getComputedStyle(el).opacity, '1', 'retargeted to ::after');
}, 'pseudoElement animations do not apply to the originating element');

test((t) => {
  const el = stage(t, '');
  const s = document.createElement('style');
  s.textContent = '.sp::before { content: "x" }';
  document.head.appendChild(s);
  t.add_cleanup(() => s.remove());
  el.className = 'sp';
  const a = el.animate({opacity: [0.2, 0.2]}, {duration: 100000, pseudoElement: '::before'});
  t.add_cleanup(() => a.cancel());
  assert_equals(pcs(el, '::before', 'opacity'), '0.2');
  assert_equals(pcs(el, '::after', 'opacity'), '1');
}, 'Element.animate with pseudoElement animates the pseudo-element');

test((t) => {
  const el = stage(t, 'pb');
  const list = el.getAnimations({subtree: true});
  assert_equals(list.length, 1, 'the ::before CSS animation exists');
  const a = list[0];
  assert_true(a instanceof CSSAnimation);
  assert_equals(a.animationName, 'pfade');
  assert_equals(a.effect.target, el);
  assert_equals(a.effect.pseudoElement, '::before');
  a.currentTime = 500;
  assert_equals(pcs(el, '::before', 'opacity'), '0.25');
  assert_equals(getComputedStyle(el).opacity, '1');
  el.className = '';
  getComputedStyle(el).opacity;
  assert_equals(a.playState, 'idle', 'cancelled when the pseudo-element loses its animation');
}, 'CSS animations on ::before');

test((t) => {
  const el = stage(t, 'pt');
  assert_equals(pcs(el, '::after', 'opacity'), '1');
  el.classList.add('go');
  getComputedStyle(el, '::after').opacity;
  const list = el.getAnimations({subtree: true});
  assert_equals(list.length, 1, 'the ::after transition exists');
  const tr = list[0];
  assert_true(tr instanceof CSSTransition);
  assert_equals(tr.transitionProperty, 'opacity');
  assert_equals(tr.effect.pseudoElement, '::after');
  tr.currentTime = 250;
  assert_equals(pcs(el, '::after', 'opacity'), '0.75');
}, 'CSS transitions on ::after');

test((t) => {
  const el = stage(t, 'pb');
  const a = el.getAnimations({subtree: true})[0];
  assert_equals(a.playState, 'paused');
  const s = document.createElement('style');
  s.textContent = '.pb.nc::before { content: none }';
  document.head.appendChild(s);
  t.add_cleanup(() => s.remove());
  el.classList.add('nc');
  getComputedStyle(el).opacity;
  assert_equals(a.playState, 'idle', 'content: none removes ::before and cancels its animation');
  assert_equals(el.getAnimations({subtree: true}).length, 0);
}, 'A pseudo-element that stops generating a box cancels its CSS animations');
