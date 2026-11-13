// Chrome's decode of every <img> on decode.html: RGBA bytes as drawn on an sRGB 2D canvas (so color management is applied).
const out = {};
for (const img of document.images) {
  try { await img.decode(); } catch (e) { /* undecodable files reject; naturalWidth tells */ }
  if (!img.naturalWidth) { out[img.id] = null; continue; }
  const c = document.createElement('canvas');
  c.width = img.naturalWidth; c.height = img.naturalHeight;
  const g = c.getContext('2d', { willReadFrequently: true, colorSpace: 'srgb' });
  g.drawImage(img, 0, 0);
  const d = g.getImageData(0, 0, c.width, c.height).data;
  let s = '';
  for (let i = 0; i < d.length; i += 8192) s += String.fromCharCode.apply(null, d.subarray(i, i + 8192));
  out[img.id] = { w: c.width, h: c.height, rgba: btoa(s) };
}
return out;
