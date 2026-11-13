// Resource and navigation timing entries of a page with a script, a stylesheet and an image (file: URLs): which entries
// exist, in which order, with which initiatorType, and the invariants Resource Timing 2 gives their fields.
await new Promise((r) => (document.readyState === 'complete' ? r() : addEventListener('load', r)));
await new Promise((r) => setTimeout(r, 50));
const file = (u) => u.split('/').pop();
const entries = performance.getEntriesByType('resource');
const out = {
  resources: entries.map((e) => [file(e.name), e.initiatorType, e.entryType, e.responseStatus, e.encodedBodySize, e.decodedBodySize]).sort(),
  invariants: entries.every((e) => e.startTime <= e.fetchStart + 1e-9 && e.fetchStart <= e.responseEnd && e.duration === e.responseEnd - e.startTime
    && e.requestStart <= e.responseStart + 1e-9 && e.responseStart <= e.responseEnd + 1e-9),
  all: performance.getEntries().map((e) => e.entryType + ':' + file(e.name)).sort(),
  keys: Object.keys(entries[0].toJSON()).sort(),
};
const nav = performance.getEntriesByType('navigation')[0];
out.nav = {name: file(nav.name), type: nav.type, redirectCount: nav.redirectCount, initiatorType: nav.initiatorType, startTime: nav.startTime,
  ordered: nav.domInteractive <= nav.domContentLoadedEventStart && nav.domContentLoadedEventStart <= nav.domContentLoadedEventEnd
    && nav.domContentLoadedEventEnd <= nav.domComplete && nav.loadEventStart <= nav.loadEventEnd && nav.loadEventEnd === nav.duration,
  keys: Object.keys(nav.toJSON()).sort()};
out.paint = performance.getEntriesByType('paint').map((e) => e.name);
return out;
