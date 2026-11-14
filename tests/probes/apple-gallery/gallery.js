// The border boxes of the gallery items ([data-t]) with their inline transforms (an <img>: its natural size).
const o = {};
for (const el of document.querySelectorAll('[data-t]')) {
  const r = el.getBoundingClientRect();
  o[el.dataset.t] = [Math.round(r.left * 100) / 100, Math.round(r.top * 100) / 100, Math.round(r.width * 100) / 100,
    Math.round(r.height * 100) / 100, el.tagName === 'IMG' ? `natural ${el.naturalWidth}x${el.naturalHeight}` : el.style.transform];
}
return o;
