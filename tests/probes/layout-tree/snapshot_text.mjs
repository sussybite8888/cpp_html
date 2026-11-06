import { launchChrome } from '../../../tools/chrome/cdp.mjs';
import { readFileSync, writeFileSync } from 'node:fs';
// Prints the text of every layout object (DOMSnapshot), which script cannot read for ::marker and generated text.
// tools/chrome/chrome_ref.mjs --probe only evaluates script in the page, so this probe drives cdp.mjs itself.
// usage: node snapshot_text.mjs /abs/path/page.html > texts.json
const html = readFileSync(process.argv[2], 'utf8');
const chrome = await launchChrome({ width: 800, height: 600, dpr: 1 });
const page = await chrome.newPage();
await page.send('Page.enable');
await page.send('DOM.enable');
await page.send('CSS.enable');
await page.send('DOMSnapshot.enable');
const f = process.argv[2].startsWith('/') ? process.argv[2] : process.cwd() + '/' + process.argv[2];
const loaded = page.waitFor('Page.loadEventFired');
await page.send('Page.navigate', { url: 'file://' + f });
await loaded;
const snap = await page.send('DOMSnapshot.captureSnapshot', { computedStyles: [], includeDOMRects: false });
const d = snap.documents[0], S = snap.strings;
const nodes = d.nodes, layout = d.layout;
const pseudoIdx = new Map(); (nodes.pseudoType?.index || []).forEach((n, i) => pseudoIdx.set(n, S[nodes.pseudoType.value[i]]));
const attrs = (n) => { const a = nodes.attributes[n]; const o = {}; for (let i = 0; i + 1 < a.length; i += 2) o[S[a[i]]] = S[a[i + 1]]; return o; };
const out = [];
for (let i = 0; i < layout.nodeIndex.length; i++) {
  const n = layout.nodeIndex[i];
  const ti = layout.text[i];
  if (ti < 0) continue;
  // find nearest element with id
  let p = n, chain = [];
  while (p >= 0) { chain.push(p); p = nodes.parentIndex[p]; }
  let id = '', pseudo = '';
  for (const c of chain) { if (pseudoIdx.has(c) && !pseudo) pseudo = pseudoIdx.get(c); const a = attrs(c); if (a.id) { id = a.id; break; } }
  out.push({ id, pseudo, name: S[nodes.nodeName[n]], text: S[ti] });
}
console.log(JSON.stringify(out));
await chrome.close();
