// CSS Scroll Anchoring 1 as Chrome applies it: the scroll offset after content before the anchor changes (sizes, insertions,
// removals), with the suppression triggers, overflow-anchor, excluded boxes (fixed, positioned, sticky), text anchors, element
// scrollers, horizontal and RTL anchoring. Each scenario runs in an iframe; the offset is read after two animation frames.
async function scenario(html, steps, size = [300, 300]) {
  const f = document.createElement('iframe');
  f.width = size[0];
  f.height = size[1];
  f.style.cssText = 'border:0;display:block';
  document.body.appendChild(f);
  const d = f.contentDocument;
  d.open();
  d.write('<!doctype html><style>html,body{margin:0} .k{height:100px}</style>' + html);
  d.close();
  const raf = () => new Promise((r) => f.contentWindow.requestAnimationFrame(r));
  await raf();
  await raf();
  const frames = async (n = 3) => { for (let i = 0; i < n; i++) await raf(); };
  const result = await steps(d, f.contentWindow, frames);
  f.remove();
  return result;
}
const $ = (d, id) => d.getElementById(id);
const column = (n, extra = '') => `<div id=top></div>${Array.from({length: n}, (_, i) => `<div class=k id=k${i} ${extra}></div>`).join('')}`;
const out = {};

out.insertAbove = await scenario(column(30), async (d, w, frames) => {
  const r = [];
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px'; await frames(); r.push(w.scrollY);
  $(d, 'top').style.height = '30px'; await frames(); r.push(w.scrollY);
  $(d, 'top').style.height = '0px'; await frames(); r.push(w.scrollY);
  const n = d.createElement('div'); n.style.height = '250px'; d.body.insertBefore(n, $(d, 'k0')); await frames(); r.push(w.scrollY);
  n.remove(); await frames(); r.push(w.scrollY);
  return r;
});
out.changeBelow = await scenario(column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'k20').style.height = '300px'; await frames();
  return [w.scrollY];
});
out.changeAnchor = await scenario(column(30), async (d, w, frames) => {
  const r = [];
  w.scrollTo(0, 500);
  $(d, 'k5').style.height = '300px'; await frames(); r.push(w.scrollY);
  $(d, 'k5').style.height = '100px'; await frames(); r.push(w.scrollY);
  return r;
});
out.atOrigin = await scenario(column(30), async (d, w, frames) => {
  $(d, 'top').style.height = '100px'; await frames();
  return [w.scrollY];
});
out.nearOrigin = await scenario(column(30), async (d, w, frames) => {
  w.scrollTo(0, 1);
  $(d, 'top').style.height = '100px'; await frames();
  return [w.scrollY];
});
const triggers = {
  marginTop: (e) => { e.style.marginTop = '7px'; },
  paddingTop: (e) => { e.style.paddingTop = '7px'; },
  width: (e) => { e.style.width = '120px'; },
  height: (e) => { e.style.height = '110px'; },
  minHeight: (e) => { e.style.minHeight = '120px'; },
  maxHeight: (e) => { e.style.maxHeight = '90px'; },
  top: (e) => { e.style.position = 'relative'; e.style.top = '3px'; },
  position: (e) => { e.style.position = 'relative'; },
  transform: (e) => { e.style.transform = 'translateY(3px)'; },
  borderTop: (e) => { e.style.borderTop = '4px solid'; },
  background: (e) => { e.style.background = 'red'; },
  display: (e) => { e.style.display = 'block'; },
  marginBottom: (e) => { e.style.marginBottom = '9px'; },
  float: (e) => { e.style.cssFloat = 'left'; e.style.width = '100%'; },
};
for (const [name, apply] of Object.entries(triggers)) {
  out['trigger anchor ' + name] = await scenario(column(30), async (d, w, frames) => {
    w.scrollTo(0, 500);
    apply($(d, 'k5'));
    $(d, 'top').style.height = '100px';
    await frames();
    return [w.scrollY];
  });
}
for (const [name, apply] of Object.entries(triggers)) {
  out['trigger ancestor ' + name] = await scenario('<div id=wrap>' + column(30) + '</div>', async (d, w, frames) => {
    w.scrollTo(0, 500);
    apply($(d, 'wrap'));
    $(d, 'top').style.height = '100px';
    await frames();
    return [w.scrollY];
  });
}
out.triggerSibling = await scenario(column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'k2').style.marginTop = '20px';  // before the anchor: not on its ancestor chain
  await frames();
  return [w.scrollY];
});
out.anchorNone = await scenario(column(30), async (d, w, frames) => {
  const r = [];
  $(d, 'k5').style.overflowAnchor = 'none';
  await frames();
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px'; await frames(); r.push(w.scrollY);
  return r;
});
out.anchorNoneAfterScroll = await scenario(column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  await frames();
  $(d, 'k5').style.overflowAnchor = 'none';
  $(d, 'top').style.height = '100px'; await frames();
  return [w.scrollY];
});
out.rootNone = await scenario(column(30), async (d, w, frames) => {
  d.documentElement.style.overflowAnchor = 'none';
  await frames();
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px'; await frames();
  return [w.scrollY];
});
out.bodyNone = await scenario(column(30), async (d, w, frames) => {
  d.body.style.overflowAnchor = 'none';
  await frames();
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px'; await frames();
  return [w.scrollY];
});
out.fixedFirst = await scenario('<div id=bar style="position:fixed;top:0;left:0;width:100px;height:50px"></div>' + column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'bar').style.height = '80px'; await frames();
  return [w.scrollY];
});
out.stickyFirst = await scenario('<div id=bar style="position:sticky;top:0;height:50px"></div>' + column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'bar').style.height = '80px'; await frames();
  return [w.scrollY];
});
out.absoluteInScroller = await scenario('<div style="position:relative">' + '<div id=ab style="position:absolute;top:500px;left:0;width:50px;height:50px"></div>' + column(30) + '</div>', async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px'; await frames();
  return [w.scrollY];
});
out.textAnchor = await scenario('<div id=top></div>' + Array.from({length: 80}, (_, i) => `<span id=t${i}>line ${i} text text text text text text text text text text text text</span><br>`).join(''), async (d, w, frames) => {
  const r = [];
  w.scrollTo(0, 300);
  $(d, 'top').style.height = '60px'; await frames(); r.push(w.scrollY);
  const n = d.createElement('div'); n.textContent = 'inserted'; n.style.height = '33px'; d.body.insertBefore(n, $(d, 't0')); await frames(); r.push(w.scrollY);
  return r;
});
out.tallAnchor = await scenario('<div id=top></div><div id=tall style="height:2000px"><div class=k></div><div class=k></div><div class=k id=inner></div><div class=k></div></div>', async (d, w, frames) => {
  w.scrollTo(0, 250);
  $(d, 'top').style.height = '90px'; await frames();
  return [w.scrollY];
});
out.nearEnd = await scenario(column(10), async (d, w, frames) => {
  const r = [];
  w.scrollTo(0, 5000);
  r.push(w.scrollY);
  $(d, 'top').style.height = '100px'; await frames(); r.push(w.scrollY);
  $(d, 'top').style.height = '0'; await frames(); r.push(w.scrollY);
  return r;
});
out.shrinkContent = await scenario(column(10), async (d, w, frames) => {
  w.scrollTo(0, 700);
  $(d, 'k9').remove(); await frames();
  return [w.scrollY];
});
out.element = await scenario('<div id=s style="width:200px;height:200px;overflow:auto"><div id=top></div>' + Array.from({length: 8}, (_, i) => `<div class=k id=e${i}></div>`).join('') + '</div>', async (d, w, frames) => {
  const s = $(d, 's');
  const r = [];
  s.scrollTop = 250;
  $(d, 'top').style.height = '60px'; await frames(); r.push(s.scrollTop, w.scrollY);
  s.style.overflowAnchor = 'none';
  $(d, 'top').style.height = '160px'; await frames(); r.push(s.scrollTop);
  return r;
});
out.nestedScrollerAsAnchor = await scenario('<div id=top></div><div id=s style="height:150px;overflow:auto;margin-top:20px"><div style="height:600px"></div></div>' + column(20), async (d, w, frames) => {
  const r = [];
  w.scrollTo(0, 100);
  $(d, 's').scrollTop = 200;  // scrolling the inner box does not move the outer anchor
  await frames(); r.push(w.scrollY, $(d, 's').scrollTop);
  $(d, 'top').style.height = '40px'; await frames(); r.push(w.scrollY, $(d, 's').scrollTop);
  return r;
});
out.horizontal = await scenario('<div style="white-space:nowrap;width:5000px"><span id=lead style="display:inline-block;width:0;height:50px"></span>' + Array.from({length: 40}, (_, i) => `<span class=h id=h${i} style="display:inline-block;width:100px;height:50px"></span>`).join('') + '</div>', async (d, w, frames) => {
  const r = [];
  w.scrollTo(500, 0);
  $(d, 'lead').style.width = '80px'; await frames(); r.push(w.scrollX);
  return r;
});
out.rtl = await scenario('<div dir=rtl style="width:3000px;height:50px;white-space:nowrap"><span id=lead style="display:inline-block;width:0;height:50px"></span>' + Array.from({length: 30}, (_, i) => `<span id=h${i} style="display:inline-block;width:100px;height:50px"></span>`).join('') + '</div>', async (d, w, frames) => {
  const r = [];
  r.push(w.scrollX);
  w.scrollTo(-500, 0);
  r.push(w.scrollX);
  $(d, 'lead').style.width = '80px'; await frames(); r.push(w.scrollX);
  return r;
});
out.userScrollThenChange = await scenario(column(30), async (d, w, frames) => {
  const r = [];
  w.scrollTo(0, 500); await frames();
  w.scrollTo(0, 300); // a new scroll chooses a new anchor
  $(d, 'top').style.height = '100px'; await frames(); r.push(w.scrollY);
  return r;
});
out.twoChangesOneFrame = await scenario(column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'top').style.height = '100px';
  $(d, 'k0').style.height = '150px';
  $(d, 'k1').style.height = '10px';
  await frames();
  return [w.scrollY];
});
out.displayNoneAbove = await scenario(column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'k1').style.display = 'none'; await frames();
  const a = w.scrollY;
  $(d, 'k1').style.display = ''; await frames();
  return [a, w.scrollY];
});
out.contentVisibilityBelow = await scenario(column(30), async (d, w, frames) => {
  w.scrollTo(0, 500);
  $(d, 'k1').style.visibility = 'hidden'; $(d, 'k1').style.height = '10px'; await frames();
  return [w.scrollY];
});
for (const key of Object.keys(out)) out[key] = out[key].join(',');
return out;
