// style-animations probe: computed values of CSS animations and transitions at animation times 0, 250 and 1000 ms
// (each animation paused and its currentTime set explicitly), one row per (element, property, time):
//   id, property, time, getComputedStyle(el).getPropertyValue(property)
// joined with tabs and newlines. The transitions start when the `go` class is added to the t* elements (after their
// first style). The C++ test (src/style/test/animation_test.cpp) styles the same page and compares row by row.
const els = [...document.querySelectorAll('[data-p]')];
for (const el of els) getComputedStyle(el).opacity;
for (const el of els) if (el.id.startsWith('t')) el.classList.add('go');
for (const el of els) getComputedStyle(el).opacity;
const anims = document.getAnimations();
for (const a of anims) a.pause();
const rows = [];
for (const time of [0, 250, 1000]) {
  for (const a of anims) a.currentTime = time;
  for (const el of els) {
    const cs = getComputedStyle(el);
    for (const p of el.dataset.p.split(' ')) rows.push([el.id, p, String(time), cs.getPropertyValue(p)].join('\t'));
  }
}
rows.push(['_', 'animations', '', anims.map((a) => a.constructor.name + ':' + (a.animationName || a.transitionProperty) +
                                                    '@' + a.effect.target.id).join(',')].join('\t'));
return rows.join('\n');
