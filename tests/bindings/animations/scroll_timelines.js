// Scroll-driven Animations 1: ScrollTimeline / ViewTimeline objects, their progress from a real scroller, and the
// animation-timeline property (scroll(), named scroll timelines) (WPT scroll-animations/scroll-timelines/*, css/*).
const frame = () => new Promise((r) => requestAnimationFrame(r));
const frames = async (n) => { for (let i = 0; i < n; i++) await frame(); };
function scroller(t) {
  const s = document.createElement('div');
  s.style.cssText = 'width: 100px; height: 100px; overflow: scroll; scroll-timeline: --tl block';
  s.innerHTML = '<div style="height: 300px"></div><div class=sub style="height: 20px"></div><div style="height: 180px"></div>';
  document.body.appendChild(s);
  t.add_cleanup(() => s.remove());
  return s;
}

promise_test(async (t) => {
  const s = scroller(t);
  const tl = new ScrollTimeline({source: s, axis: 'block'});
  assert_equals(tl.source, s);
  assert_equals(tl.axis, 'block');
  assert_equals(tl.duration, 100);
  await frames(2);
  assert_equals(tl.currentTime, 0);
  s.scrollTop = 200;   // the scroll range is 400px
  await frames(2);
  assert_approx_equals(tl.currentTime, 50, 0.5);
  const def = new ScrollTimeline();
  assert_equals(def.source, document.scrollingElement);
  assert_throws_js(TypeError, () => new ScrollTimeline({axis: 'diagonal'}));
}, 'ScrollTimeline progress');

promise_test(async (t) => {
  const s = scroller(t);
  const target = s.querySelector('.sub');
  const a = target.animate({opacity: [0, 1]}, {timeline: new ScrollTimeline({source: s})});
  assert_true(a.timeline instanceof ScrollTimeline);
  await frames(2);
  s.scrollTop = 100;
  await frames(3);
  assert_approx_equals(Number(getComputedStyle(target).opacity), 0.25, 0.01);
  assert_equals(a.effect.getComputedTiming().duration, 100, 'the duration fills the timeline');
  a.cancel();
}, 'an animation on a scroll timeline');

promise_test(async (t) => {
  const s = scroller(t);
  const sub = s.querySelector('.sub');
  const style = document.createElement('style');
  style.textContent = '@keyframes sfade { from { opacity: 0 } to { opacity: 1 } } .driven { animation: sfade linear; animation-timeline: --tl }';
  document.head.appendChild(style);
  t.add_cleanup(() => style.remove());
  sub.className = 'sub driven';
  await frames(2);
  s.scrollTop = 300;
  await frames(3);
  assert_approx_equals(Number(getComputedStyle(sub).opacity), 0.75, 0.01, 'named scroll timeline from the ancestor');
  const v = new ViewTimeline({subject: sub});
  assert_equals(v.subject, sub);
  assert_true(v instanceof ScrollTimeline);
  assert_throws_js(TypeError, () => new ViewTimeline({}));
}, 'animation-timeline with a named scroll timeline; ViewTimeline');
