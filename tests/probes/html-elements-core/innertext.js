// html-elements-core: HTMLElement.innerText (HTML 3.2.8 "rendered text collection steps") of the elements of innertext.html, with layout.
// Captured with:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/html-elements-core/innertext.js --out tests/probes/html-elements-core/innertext.chrome.json
// html_render matches Chrome on 17 of 20 cases. Expected differences need computed style, which html cannot read (the style module
// installs HTMLElement::setInnerTextProvider): t5 visibility:hidden text, t11 text-transform, t18 blockified flex items.
const out = {};
for (const e of document.querySelectorAll('body > div')) out[e.id] = JSON.stringify(e.innerText);
return out;
