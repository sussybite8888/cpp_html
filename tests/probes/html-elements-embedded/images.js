// html-elements-embedded: HTMLImageElement behaviour for 35 cases: complete / naturalWidth / naturalHeight / currentSrc right after
// the assignment ("sync") and after everything settled ("final"), plus the order of the load/error events. The events of data:
// URLs (decoded inside the update microtask) and of file URLs (real I/O latency in Chrome) are ordered separately: how the two
// groups interleave depends on I/O timing, not on the element code.
// Expected failures in this engine: c36_picture_avif (no AVIF decoder) and c29_svg (SVG images arrive with the svg package).
// Captured with: node tools/chrome/chrome_ref.mjs --probe tests/probes/html-elements-embedded/images.js
//   --out tests/probes/html-elements-embedded/images.chrome.json (runs on images.html next to this file).
const P = {
  p1: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGP4z8AAAAMBAQDJ/pLvAAAAAElFTkSuQmCC',
  p2x3: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAADCAIAAAA2iEnWAAAAD0lEQVR4nGNg+M8AQigUAD7WBfvYlYOaAAAAAElFTkSuQmCC',
  p4: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAEElEQVR4nGNgYPiPhIjiAACOsw/xs6MvMwAAAABJRU5ErkJggg==',
  p8x6: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAGCAIAAABxZ0isAAAAEklEQVR4nGP4/58BK8IuSicJADXqX6HSQH1fAAAAAElFTkSuQmCC',
  p30x20: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAB4AAAAUCAIAAAAVyRqTAAAAHklEQVR4nGNg+P+fVmjU6FGjR40eNXrU6FGjh6LRAKCtq42m0kBuAAAAAElFTkSuQmCC',
  p60x40: 'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAADwAAAAoCAIAAAAt2Q6oAAAAP0lEQVR4nO3OAQkAMAzAsPk3vct4B4EIyOzsOfN9IB0mLS0dIC0tHSAtLR0gLS0dIC0tHSAtLR0gLS0dcDL9AHOvrk+6OcIlAAAAAElFTkSuQmCC',
  broken: 'data:image/png;base64,AAAA',
  svg: 'data:image/svg+xml,' + encodeURIComponent('<svg xmlns="http://www.w3.org/2000/svg" width="40" height="30"><rect width="40" height="30" fill="green"/></svg>'),
  webp: '../../data/images/webp/ll_1x1.webp',
  missing: '../../data/images/webp/does-not-exist.png',
};
const names = new Map(Object.entries(P).map(([k, v]) => [v, k]));
const norm = (u) => (names.get(u) || u.replace(/^.*\/tests\//, '<tests>/'));
const root = document.body || document.documentElement;
const log = [];
const cases = {};
const imgs = {};
function track(id, img) {
  imgs[id] = img;
  img.addEventListener('load', () => log.push(id + ':load'));
  img.addEventListener('error', () => log.push(id + ':error'));
}
function snap(img) { return { complete: img.complete, nw: img.naturalWidth, nh: img.naturalHeight, cs: norm(img.currentSrc) }; }
function make(id, attrs, opts = {}) {
  const img = opts.factory ? new Image(...opts.factory) : document.createElement('img');
  track(id, img);
  if (opts.parent) opts.parent.appendChild(img);
  for (const [k, v] of Object.entries(attrs)) img.setAttribute(k, v);
  if (opts.append !== false && !opts.parent) root.appendChild(img);
  cases[id] = { sync: snap(img) };
  return img;
}
function picture(id, sources, imgAttrs) {
  const pic = document.createElement('picture');
  for (const s of sources) {
    const el = document.createElement('source');
    for (const [k, v] of Object.entries(s)) el.setAttribute(k, v);
    pic.appendChild(el);
  }
  root.appendChild(pic);
  return make(id, imgAttrs, { parent: pic });
}

make('c01_png', { src: P.p1 });
make('c02_png_2x3', { src: P.p2x3 });
make('c03_src_srcset_1x_2x', { src: P.p1, srcset: `${P.p2x3} 1x, ${P.p4} 2x` });
make('c04_w_sizes_px', { srcset: `${P.p2x3} 2w, ${P.p8x6} 8w`, sizes: '8px' });
make('c05_w_sizes_media', { srcset: `${P.p4} 4w, ${P.p30x20} 30w`, sizes: '(min-width: 1px) 15px, 4px' });
make('c06_w_no_sizes', { srcset: `${P.p4} 400w, ${P.p30x20} 3000w` });
make('c07_density_3x', { srcset: `${P.p60x40} 3x` });
make('c35_density_3x_floor', { srcset: `${P.p8x6} 3x` });
make('c08_srcset_2x_with_src', { src: P.p1, srcset: `${P.p2x3} 2x` });
make('c09_srcset_invalid_src', { src: P.p4, srcset: 'bogus descriptors 1q' });
{ const i = picture('c10_picture_media', [{ media: '(min-width: 1px)', srcset: P.p8x6 }, { srcset: P.p4 }], { src: P.p1 }); }
picture('c11_picture_unsupported_type', [{ type: 'image/foo', srcset: P.p8x6 }], { src: P.p1 });
// EXPECTED FAILURE: Chrome supports image/avif and picks this source; this engine cannot decode AVIF, so it treats the type as
// unsupported and falls back to the img (a real AVIF would otherwise render as a broken image).
picture('c36_picture_avif', [{ type: 'image/avif', srcset: P.p8x6 }], { src: P.p1 });
picture('c12_picture_png', [{ type: 'image/png', srcset: P.p8x6 }], { src: P.p1 });
picture('c13_picture_media_miss_then_hit', [{ media: '(min-width: 99999px)', srcset: P.p4 }, { media: '(max-width: 99999px)', srcset: P.p30x20 }], { src: P.p1 });
{
  const pic = document.createElement('picture');
  const img = document.createElement('img'); track('c14_source_after_img', img);
  img.setAttribute('src', P.p1);
  const late = document.createElement('source'); late.setAttribute('srcset', P.p8x6);
  pic.append(img, late); root.appendChild(pic);
  cases.c14_source_after_img = { sync: snap(img) };
}
make('c15_broken', { src: P.broken });
make('c16_missing_file', { src: P.missing });
make('c17_empty_src', { src: '' });
make('c18_whitespace_src', { src: '  ' + P.p2x3 + '\n' });
make('c19_invalid_url', { src: 'http://[bad' });
make('c20_no_src', {});
make('c21_empty_srcset_with_src', { src: P.p4, srcset: '' });
make('c22_webp_file', { src: P.webp });
{
  const img = make('c23_same_src_twice', { src: P.p1 });
  img.setAttribute('src', P.p1);
  cases.c23_same_src_twice.sync = snap(img);
}
{
  const img = make('c24_src_replaced', { src: P.p1 });
  img.setAttribute('src', P.p4);
  cases.c24_src_replaced.sync = snap(img);
}
make('c25_lazy_data', { src: P.p2x3, loading: 'lazy' });
make('c26_lazy_file', { src: P.webp, loading: 'lazy' });
make('c27_crossorigin_data', { src: P.p4, crossorigin: 'anonymous' });
{
  const img = make('c29_svg', { src: P.svg });
}
{
  const img = make('c30_remove_src', { src: P.p1 });
  img.removeAttribute('src');
  cases.c30_remove_src.sync = snap(img);
}
{
  const img = make('c31_image_ctor', {}, { factory: [12, 7], append: false });
  cases.c31_image_ctor.sync = Object.assign(snap(img), { w: img.width, h: img.height });
}
{
  const img = make('c32_detached', { src: P.p8x6 }, { append: false });
}

const decodeResults = {};
{
  const ok = imgs.c01_png, bad = imgs.c15_broken;
  decodeResults.ok = await ok.decode().then(() => 'resolved', (e) => e.name);
  decodeResults.broken = await bad.decode().then(() => 'resolved', (e) => e.name);
  decodeResults.noSrc = await imgs.c20_no_src.decode().then(() => 'resolved', (e) => e.name);
}
await new Promise((r) => setTimeout(r, 400));
// A second use of a source that has already loaded (the list of available images / memory cache).
{
  const again = make('c33_cached_data', { src: P.p1 });
  const file = make('c34_cached_file', { src: P.webp });
}
await new Promise((r) => setTimeout(r, 400));
for (const [id, img] of Object.entries(imgs)) {
  if (!cases[id]) cases[id] = {};
  cases[id].final = snap(img);
}
const isFile = (e) => /^c(16|22|26)_/.test(e);
return { env: { dpr: typeof devicePixelRatio === 'number' ? devicePixelRatio : null, w: typeof innerWidth === 'number' ? innerWidth : null, h: typeof innerHeight === 'number' ? innerHeight : null }, cases, order: log.filter((e) => !isFile(e)), orderFiles: log.filter(isFile), decode: decodeResults };
