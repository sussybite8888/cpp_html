// CSS Scroll Snap 1 positions as Chrome computes them: the offset after programmatic scrolls for mandatory and proximity
// containers, alignments, scroll-padding and scroll-margin, covering areas, the viewport, nested containers, the initial
// snap and the re-snap after layout. Every scenario runs in its own iframe.
async function scenario(html, steps, size = [300, 300]) {
  const f = document.createElement('iframe');
  f.width = size[0];
  f.height = size[1];
  f.style.cssText = 'border:0;display:block';
  document.body.appendChild(f);
  const d = f.contentDocument;
  d.open();
  d.write('<!doctype html><style>html,body{margin:0}</style>' + html);
  d.close();
  const raf = () => new Promise((r) => f.contentWindow.requestAnimationFrame(r));
  await raf();
  await raf();
  const result = await steps(d, f.contentWindow, raf);
  f.remove();
  return result;
}
const $ = (d, id) => d.getElementById(id);
const pages = (type, extra = '', n = 4) => `<style>#s{width:300px;height:300px;overflow:auto;scroll-snap-type:${type}} #s div{height:300px;scroll-snap-align:start}${extra}</style>
  <div id=s>${Array.from({length: n}, (_, i) => `<div id=p${i}></div>`).join('')}</div>`;
const out = {};
const targets = [0, 40, 140, 149, 150, 151, 160, 299, 300, 450, 451, 600, 899, 5000];
for (const type of ['y mandatory', 'y proximity', 'both mandatory', 'x mandatory']) {
  out['pages ' + type] = await scenario(pages(type), async (d) => {
    const s = $(d, 's');
    const r = [];
    for (const y of targets) { s.scrollTop = 0; s.scrollTo(0, y); r.push(s.scrollTop); }
    for (const y of targets) { s.scrollTop = 600; s.scrollBy(0, y - 600); r.push(s.scrollTop); }
    return r;
  });
}
out.padding = await scenario(pages('y mandatory', '#s{scroll-padding:50px 0 20px} #s div{height:200px} #p1{scroll-margin-top:10px}'), async (d) => {
  const s = $(d, 's');
  const r = [];
  for (const y of [0, 60, 100, 150, 160, 200, 300, 345, 349, 350, 400, 600]) { s.scrollTop = 0; s.scrollTo(0, y); r.push(s.scrollTop); }
  return r;
});
out.alignments = await scenario(`<style>#s{width:300px;height:100px;overflow:auto;scroll-snap-type:x mandatory;white-space:nowrap}
    #s div{display:inline-block;width:200px;height:50px} .c{scroll-snap-align:center} .e{scroll-snap-align:end} .n{scroll-snap-align:none}</style>
    <div id=s><div class=c></div><div class=c></div><div class=e></div><div class=n></div><div class=c></div></div>`, async (d) => {
  const s = $(d, 's');
  const r = [];
  for (const x of [0, 60, 75, 76, 150, 200, 225, 300, 380, 450, 500, 700]) { s.scrollLeft = 0; s.scrollTo(x, 0); r.push(s.scrollLeft); }
  return r;
});
out.rtl = await scenario(`<style>#s{width:300px;height:100px;overflow:auto;scroll-snap-type:x mandatory;direction:rtl;white-space:nowrap}
    #s div{display:inline-block;width:300px;height:50px;scroll-snap-align:start}</style><div id=s><div></div><div></div><div></div></div>`, async (d) => {
  const s = $(d, 's');
  const r = [s.scrollLeft];
  for (const x of [0, -100, -149, -151, -300, -450, -451, -600]) { s.scrollLeft = 0; s.scrollTo(x, 0); r.push(s.scrollLeft); }
  return r;
});
out.covering = await scenario(`<style>#s{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory}
    #s div{scroll-snap-align:start} #tall{height:1000px} #next{height:300px}</style><div id=s><div id=tall></div><div id=next></div></div>`, async (d) => {
  const s = $(d, 's');
  const r = [];
  for (const y of [0, 100, 400, 690, 700, 710, 800, 849, 851, 1000, 1300]) { s.scrollTop = 0; s.scrollTo(0, y); r.push(s.scrollTop); }
  return r;
});
out.viewport = await scenario(`<style>html{scroll-snap-type:y mandatory} section{height:300px;scroll-snap-align:start}</style><section></section><section></section><section></section>`, async (d, w) => {
  const r = [];
  for (const y of [0, 100, 149, 151, 300, 450, 451, 590]) { w.scrollTo(0, 0); w.scrollTo(0, y); r.push(w.scrollY); }
  return r;
});
out.bodyType = await scenario(`<style>body{scroll-snap-type:y mandatory} section{height:300px;scroll-snap-align:start}</style><section></section><section></section>`, async (d, w) => {
  w.scrollTo(0, 200);
  return [w.scrollY];
});
out.nested = await scenario(`<style>#o{width:300px;height:300px;overflow:auto;scroll-snap-type:y mandatory}
    #i{height:300px;overflow:auto;scroll-snap-type:y mandatory;scroll-snap-align:start} .p{height:200px;scroll-snap-align:start}</style>
    <div id=o><div id=i><div class=p></div><div class=p></div><div class=p></div></div><div style="height:300px"></div></div>`, async (d) => {
  const r = [];
  for (const y of [0, 90, 110, 200, 290, 400]) { $(d, 'i').scrollTop = 0; $(d, 'i').scrollTo(0, y); r.push($(d, 'i').scrollTop); }
  for (const y of [0, 100, 160, 400]) { $(d, 'o').scrollTop = 0; $(d, 'o').scrollTo(0, y); r.push($(d, 'o').scrollTop); }
  return r;
});
out.initial = await scenario(pages('y mandatory').replace('<div id=p0>', '<div id=p0 style="margin-top:120px">'), async (d) => [$(d, 's').scrollTop]);
out.initialProximity = await scenario(pages('y proximity').replace('<div id=p0>', '<div id=p0 style="margin-top:70px">'), async (d) => [$(d, 's').scrollTop]);
out.initialFar = await scenario(pages('y proximity').replace('<div id=p0>', '<div id=p0 style="margin-top:200px">'), async (d) => [$(d, 's').scrollTop]);
out.resnap = await scenario(pages('y mandatory'), async (d, w, raf) => {
  const s = $(d, 's');
  const r = [];
  s.scrollTop = 300;
  r.push(s.scrollTop);
  $(d, 'p0').style.height = '100px';
  await raf(); await raf(); await raf();
  r.push(s.scrollTop);
  $(d, 'p0').style.height = '500px';
  await raf(); await raf(); await raf();
  r.push(s.scrollTop);
  $(d, 'p0').style.height = '300px';
  await raf(); await raf(); await raf();
  r.push(s.scrollTop);
  s.style.scrollSnapType = 'none';
  await raf(); await raf();
  s.scrollTop = 140;
  r.push(s.scrollTop);
  s.style.scrollSnapType = 'y mandatory';
  await raf(); await raf(); await raf();
  r.push(s.scrollTop);
  return r;
});
out.resnapProximityUser = await scenario(pages('y proximity'), async (d, w, raf) => {
  const s = $(d, 's');
  const r = [];
  s.scrollTop = 150;  // far from every position: stays
  r.push(s.scrollTop);
  $(d, 'p3').style.height = '350px';
  await raf(); await raf(); await raf();
  r.push(s.scrollTop);
  return r;
});
out.stopAlways = await scenario(pages('y mandatory', '#p1{scroll-snap-stop:always}'), async (d) => {
  const s = $(d, 's');
  const r = [];
  for (const y of [0, 500, 900]) { s.scrollTop = 0; s.scrollTo(0, y); r.push(s.scrollTop); }
  s.scrollTop = 0;
  s.scrollBy(0, 900);
  r.push(s.scrollTop);
  return r;
});
for (const key of Object.keys(out)) out[key] = out[key].join(',');
return out;
