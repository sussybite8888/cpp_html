// github-hero: the reduced repro of github.com's blank hero (hero.html). Chrome: no callback throws, 0 remounts, hero opacity 1.
// This engine at pkg/github-hero: "webgl" passes (getContext returns null); "intl" (Intl is not defined: package js-intl)
// and "animate" (Element.animate is not a function: package style-animations) still throw, so 50 remounts and opacity 0.
// Captured with:
//   node tools/chrome/chrome_ref.mjs tests/probes/github-hero/hero.html --probe tests/probes/github-hero/hero.js --out tests/probes/github-hero/hero.chrome.json
const r = window.reproResult;
return {remounts: r.remounts, results: r.results, errors: r.errors,
        heroOpacity: getComputedStyle(document.getElementById('hero')).opacity,
        stat: document.getElementById('stat').textContent};
