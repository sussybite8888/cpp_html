const r = id => { const b = document.getElementById(id).getBoundingClientRect(); return [Math.round(b.width*100)/100, Math.round(b.height*100)/100]; };
const res = {};
const ids = []; for (let i = 1; i <= 11; ++i) ids.push('i' + i);
for (const id of ids) res[id] = r(id);
// dynamic changes
const mk = (html) => { const d = document.createElement('div'); d.innerHTML = html; document.body.appendChild(d); return d; };
const svg = "data:image/svg+xml,%3Csvg%20xmlns=%27http://www.w3.org/2000/svg%27%20width=%2710%27%20height=%2710%27/%3E";
let d = mk(`<picture><source id=s srcset="${svg}" width=84 height=29><img id=d1 src="${svg}" width=25 height=25></picture>`);
const s = d.querySelector('#s'), img = d.querySelector('#d1');
res.d_initial = r('d1');
s.setAttribute('width', '60'); res.d_width60 = r('d1');
s.removeAttribute('width'); res.d_nowidth = r('d1');
s.removeAttribute('height'); res.d_noheight = r('d1');
s.setAttribute('height', '30'); s.setAttribute('width', '90'); res.d_90x30 = r('d1');
s.setAttribute('media', 'not all'); res.d_media_off = r('d1');
s.setAttribute('media', 'all'); res.d_media_on = r('d1');
s.remove(); res.d_removed = r('d1');
img.parentElement.insertBefore(s, img); res.d_reinserted = r('d1');
// viewport-dependent media
d = mk(`<picture><source id=s2 media="(min-width: 100000px)" srcset="${svg}" width=84 height=29><img id=d2 src="${svg}" width=25 height=25></picture>`);
res.d2_initial = r('d2');
d.querySelector('#s2').setAttribute('media', '(min-width: 1px)'); res.d2_media_match = r('d2');
d.querySelector('#s2').removeAttribute('srcset'); res.d2_no_srcset = r('d2');
return res;
