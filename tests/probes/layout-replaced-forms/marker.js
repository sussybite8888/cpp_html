// The inline size and line height of an inside marker whose list-style-image has no natural size (a gradient):
// the text starts after the marker image and the gap.
const out = {};
for (const id of ['a', 'b', 'c', 'd']) {
  const li = document.getElementById(id);
  const r = document.createRange();
  r.selectNodeContents(li);
  const rect = r.getBoundingClientRect();
  out[id] = { textLeft: rect.left, textRight: rect.right, liHeight: li.getBoundingClientRect().height, fontSize: parseFloat(getComputedStyle(li).fontSize) };
}
return out;
