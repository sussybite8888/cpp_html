// The border boxes of the gallery items ([data-t]) with their inline transforms (an <img>: its natural size).
const o = {};
for (const el of document.querySelectorAll('[data-t]')) {
  const r = el.getBoundingClientRect();
  o[el.dataset.t] = [r.left, r.top, r.width, r.height].map((x) => Math.round(x * 100) / 100).join(' ') + ' | ' +
    (el.tagName === 'IMG' ? `natural ${el.naturalWidth}x${el.naturalHeight}` : el.style.transform);
}
return o;
