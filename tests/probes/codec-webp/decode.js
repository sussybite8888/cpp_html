// Chrome 155 decode of every still WebP in tests/data/images/webp: RGBA bytes as drawn on a 2D canvas (EXIF orientation is NOT applied to WebP).
const out = {};
for (const img of document.images) {
  try { await img.decode(); } catch (e) { /* damaged files may reject; naturalWidth tells */ }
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
