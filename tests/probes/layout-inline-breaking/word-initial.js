// Soft wrap opportunities between a character at the start of a word and the one after it: pairs.js has an `x` in front
// of every pair, which hides UAX #14 LB20a and whatever looks further back. One table per thing that can come before.
const samples = ['a','1',',','.','-','(',')','"',"'",'/','%','$','!','?',':',';','#','+','=','_','&','*','@',
 ' ','­','¡','£','§','«','°','·','·','´','»','¿','×','é','Ā','́',
 '‐','‑','‒','–','—','‘','’','“','”','†','•','…','‰','′','‹','›','⁄','€','⁠','™','−','​','‌','‍','●','★','✨',
 '　','、','。','々','〈','〉','「','」','〜','ぁ','あ','っ','ゝ','ァ','ア','・','ー','一','가','ᄀ','ᅡ','ᆨ',
 '﹑','！','（','）','，','？','Ａ','ａ','￥','א','י','־','ا','١','क','ा','ก','ำ','\u{1F600}','\u{1F3FD}','\u{1F1E6}','￼'];
const contexts = [['start',''],['space','x '],['nbsp','x '],['newline','x\n'],['zwsp','x​'],['ideograph','日'],['hebrew','א']];
const out = {samples: samples.map(s => s.codePointAt(0).toString(16))};
const host = document.createElement('div');
document.body.appendChild(host);
for (const [name, before] of contexts) {
  host.textContent = '';
  const cells = [];
  const frag = document.createDocumentFragment();
  for (const a of samples) for (const b of samples) {
    const d = document.createElement('div');
    d.style.cssText = 'width:0;font:16px Helvetica;white-space:pre-line';
    d.textContent = before + a + b + 'x';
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
      const i = before.length + a.length;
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
