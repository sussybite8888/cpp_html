// html-elements-core: HTMLElement.innerText (HTML 3.2.8 "rendered text collection steps") of the elements of innertext.html, with layout.
// Captured with:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/html-elements-core/innertext.js --out tests/probes/html-elements-core/innertext.chrome.json
const out = {};
for (const e of document.querySelectorAll('body > div')) out[e.id] = JSON.stringify(e.innerText);
return out;
