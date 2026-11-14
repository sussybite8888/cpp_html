// The pattern github.com's hero uses (the reason this package was scheduled early): Element.animate on an image
// inside a React commit, then pause(), play() and cancel() on the result, and the finished promise.
const frame = () => new Promise((r) => requestAnimationFrame(r));

promise_test(async (t) => {
  const img = document.createElement('img');
  img.style.cssText = 'width: 10px; height: 10px; display: block';
  document.body.appendChild(img);
  t.add_cleanup(() => img.remove());
  const a = img.animate([{opacity: 0}, {opacity: 1}], {duration: 400, easing: 'ease-out', fill: 'both'});
  a.pause();
  assert_equals(getComputedStyle(img).opacity, '0', 'held at the start while paused');
  await frame();
  assert_equals(getComputedStyle(img).opacity, '0');
  a.play();
  await a.ready;
  a.currentTime = 400;
  await a.finished;
  assert_equals(getComputedStyle(img).opacity, '1', 'filled forwards');
  a.cancel();
  assert_equals(getComputedStyle(img).opacity, '1', 'base value after cancel');
  const b = img.animate({transform: ['translateY(8px)', 'none'], opacity: [0, 1]}, 300);
  b.cancel();
  b.play();
  b.finish();
  await b.finished;
}, 'animate / pause / play / cancel / finished');
