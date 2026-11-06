// Soft wrap opportunities between characters of many Unicode line break classes, by word-break/line-break mode and
// language; the same probe runs in Chrome and in html_render, and compare_pairs.py compares them.
const samples = ['a','1',',','.','-','(',')','"',"'",'/','%','$','!','?',':',';','#','+','=','_','&','*','@',
 ' ','­','¡','£','§','«','°','·','·','´','»','¿','×','é','Ā','́',
 '‐','‑','‒','–','—','‘','’','“','”','†','•','…','‰','′','‹','›','⁄','€','⁠','™','−','​','‌','‍','●','★','✨',
 '　','、','。','々','〈','〉','「','」','〜','ぁ','あ','っ','ゝ','ァ','ア','・','ー','一','가','ᄀ','ᅡ','ᆨ',
 '﹑','！','（','）','，','？','Ａ','ａ','￥','א','י','־','ا','١','क','ा','ก','ำ','\u{1F600}','\u{1F3FD}','\u{1F1E6}','￼'];
const modes = [['normal','en',''],['normal','ja',''],['loose','ja','line-break:loose'],['strict','ja','line-break:strict'],['lnormal','ja','line-break:normal'],['loosezh','zh','line-break:loose'],['breakAll','en','word-break:break-all'],['keepAll','en','word-break:keep-all'],['anywhere','en','line-break:anywhere']];
const out = {samples: samples.map(s => s.codePointAt(0).toString(16))};
const host = document.createElement('div');
document.body.appendChild(host);
for (const [name, lang, css] of modes) {
  host.textContent = '';
  host.lang = lang;
  const cells = [];
  const frag = document.createDocumentFragment();
  for (const a of samples) for (const b of samples) {
    const d = document.createElement('div');
    d.style.cssText = 'width:0;font:16px Helvetica;' + css;
    d.textContent = 'x' + a + b + 'x';
    frag.appendChild(d);
    cells.push(d);
  }
  host.appendChild(frag);
  const rows = [];
  const range = document.createRange();
  let k = 0;
  for (const a of samples) {
    let row = '';
    for (const b of samples) {
      const t = cells[k++].firstChild;
      const i = 1 + a.length;
      range.setStart(t, i - a.length); range.setEnd(t, i);
      const ra = range.getClientRects();
      range.setStart(t, i); range.setEnd(t, i + b.length);
      const rb = range.getClientRects();
      const ta = ra.length ? ra[ra.length - 1].top : null, tb = rb.length ? rb[0].top : null;
      row += ta !== null && tb !== null && Math.abs(ta - tb) > 1 ? '1' : '0';
    }
    rows.push(row);
  }
  out[name] = rows;
}
host.remove();
return out;
