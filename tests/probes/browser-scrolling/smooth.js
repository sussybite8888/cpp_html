// Smooth-scroll timing: scrollY at every animation frame of window.scrollTo({top, behavior: 'smooth'}) for three distances,
// as (ms since the call, scrollY). Chrome's curve is an ease-in-out whose duration is sqrt(distance) frames, at most 0.7 s.
const out = {};
for (const distance of [100, 400, 1500, 4000, 10000, 30000]) {
  window.scrollTo({top: 0, behavior: 'instant'});
  await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
  const samples = [];
  const start = performance.now();
  let ended = null;
  window.addEventListener('scrollend', () => { ended = performance.now() - start; }, {once: true});
  window.scrollTo({top: distance, behavior: 'smooth'});
  await new Promise((resolve) => {
    const tick = () => {
      samples.push([Math.round(performance.now() - start), window.scrollY]);
      if (window.scrollY === distance && ended !== null) resolve();
      else if (performance.now() - start > 4000) resolve();
      else requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
  });
  const moving = samples.filter((s) => s[1] > 0);
  out['d' + distance] = {
    frames: samples.length,
    firstMovedAt: moving.length ? moving[0][0] : null,
    reachedAt: (samples.find((s) => s[1] === distance) || [null])[0],
    scrollendAt: ended === null ? null : Math.round(ended),
    quarter: (samples.find((s) => s[1] >= distance / 4) || [null])[0],
    half: (samples.find((s) => s[1] >= distance / 2) || [null])[0],
    threeQuarters: (samples.find((s) => s[1] >= distance * 3 / 4) || [null])[0],
    samples,
  };
}
return out;
