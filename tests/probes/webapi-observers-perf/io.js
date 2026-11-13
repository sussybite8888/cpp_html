// IntersectionObserver entries of every element of a scroller-heavy page (implicit root, an explicit scroller root with
// rootMargin, several thresholds), after the first update and after scrolling the page and the scrollers.
const frames = async (n = 3) => { for (let i = 0; i < n; i++) await new Promise((r) => requestAnimationFrame(r)); await new Promise((r) => setTimeout(r, 50)); };
const round = (v) => Math.round(v * 1000) / 1000;
const rect = (r) => r && [round(r.x), round(r.y), round(r.width), round(r.height)];
const elements = [...document.querySelectorAll('body *')].filter((e) => e.id);
const out = {};
function snapshot(label, observerInit) {
  const result = {};
  const observer = new IntersectionObserver((entries) => {
    for (const e of entries) result[e.target.id] = { i: e.isIntersecting, r: round(e.intersectionRatio), b: rect(e.boundingClientRect), x: rect(e.intersectionRect), root: rect(e.rootBounds) };
  }, observerInit);
  elements.forEach((e) => observer.observe(e));
  return { observer, result, label };
}
const implicit = snapshot('implicit', { threshold: [0, 0.25, 0.5, 0.75, 1] });
const margined = snapshot('margined', { rootMargin: '20px 10% -5px 0px', threshold: [0, 0.5, 1] });
const s1 = document.getElementById('s1');
const scrollerRoot = (() => {
  const result = {};
  const observer = new IntersectionObserver((entries) => {
    for (const e of entries) result[e.target.id] = { i: e.isIntersecting, r: round(e.intersectionRatio), b: rect(e.boundingClientRect), x: rect(e.intersectionRect), root: rect(e.rootBounds) };
  }, { root: s1, rootMargin: '10px', threshold: [0, 0.5, 1] });
  for (const e of s1.querySelectorAll('*')) if (e.id) observer.observe(e);
  return { observer, result, label: 'scroller' };
})();
const all = [implicit, margined, scrollerRoot];
const collect = (stage) => { out[stage] = {}; for (const s of all) { out[stage][s.label] = JSON.parse(JSON.stringify(s.result)); for (const k of Object.keys(s.result)) delete s.result[k]; } };
await frames();
collect('initial');
s1.scrollTop = 140;
document.getElementById('nested').scrollTop = 35;
await frames();
collect('scrolled-scroller');
window.scrollTo(0, 700);
await frames();
collect('scrolled-page');
window.scrollTo(0, 2400);
s1.scrollTop = 0;
await frames();
collect('scrolled-far');
return out;
