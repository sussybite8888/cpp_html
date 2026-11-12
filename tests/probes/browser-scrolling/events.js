// When scroll and scrollend events fire relative to animation frames: an instant scroll, a smooth scroll, an element's smooth
// scroll, and two scrolls in one frame. Entries are [frame number, name]; "raf" marks the animation frame callbacks.
let frame = 0;
const log = [];
const raf = () => { frame++; log.push([frame, 'raf']); requestAnimationFrame(raf); };
requestAnimationFrame(raf);
const mark = (name) => () => log.push([frame, name]);
window.addEventListener('scroll', mark('scroll'));
window.addEventListener('scrollend', mark('scrollend'));
const s = document.getElementById('s');
s.addEventListener('scroll', mark('s.scroll'));
s.addEventListener('scrollend', mark('s.scrollend'));
const frames = (n) => new Promise((resolve) => { const target = frame + n; const wait = () => (frame >= target ? resolve() : requestAnimationFrame(wait)); wait(); });
const out = {};
async function run(name, fn, n = 12) {
  await frames(3);
  log.length = 0;
  const base = frame;
  fn();
  await frames(n);
  out[name] = log.filter((e) => e[1] !== 'raf').map((e) => (e[0] - base) + ' ' + e[1]).join(',');
}
await run('instant', () => window.scrollTo({top: 100, behavior: 'instant'}));
await run('instantTwiceInOneTask', () => { window.scrollTo({top: 200, behavior: 'instant'}); window.scrollTo({top: 300, behavior: 'instant'}); });
await run('smooth100', () => window.scrollTo({top: 400, behavior: 'smooth'}), 20);
await run('smoothNoop', () => window.scrollTo({top: 400, behavior: 'smooth'}));
await run('elementSmooth', () => s.scrollTo({top: 100}), 20);
await run('elementInstant', () => s.scrollTo({top: 0, behavior: 'instant'}));
await run('scrollTopSetter', () => { s.scrollTop = 50; }, 20);
await run('interruptedByInstant', () => { window.scrollTo({top: 1000, behavior: 'smooth'}); setTimeout(() => window.scrollTo({top: 0, behavior: 'instant'}), 100); }, 20);
return out;
