await new Promise(r => setTimeout(r, 50));
const o = {};
for (const el of document.querySelectorAll('[data-t]')) { const r = el.getBoundingClientRect(); o[el.dataset.t] = [Math.round(r.width*100)/100, Math.round(r.height*100)/100]; }
return o;
