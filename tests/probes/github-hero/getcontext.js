// github-hero: HTMLCanvasElement.getContext for context ids this engine has no context for (HTML §4.12.5.1: an unsupported
// value returns null; WebGL context creation that fails returns null). github.com's landing page detects WebGL with
// `c.getContext("webgl") || c.getContext("experimental-webgl")` inside a React passive effect; a throw there sends its
// error boundary into a remount loop. Known differences, by design: "webgpu" is a GPUCanvasContext in Chrome and null here
// (no WebGPU, ARCHITECTURE.md §19); Chrome converts `options` to its context-attributes dictionary before it looks at the
// id, so a throwing getter throws even for an unknown id (canvas2d owns the options parser). Captured with:
//   node tools/chrome/chrome_ref.mjs --probe tests/probes/github-hero/getcontext.js --out tests/probes/github-hero/getcontext.chrome.json
const describe = (f) => {
  try {
    const v = f();
    if (v === null) return 'null';
    if (typeof v === 'object') return 'object ' + Object.prototype.toString.call(v);
    return typeof v + ' ' + String(v);
  } catch (e) {
    return 'throws ' + (e && e.name);
  }
};
const out = {};
for (const id of ['webgl', 'experimental-webgl', 'webgl2', 'webgpu', 'BitmapRenderer', 'bogus', '', '2D', 'WebGL', 'webgl ', ' webgl', 'webgl3', 'experimental-webgl2', 'moz-webgl', 'null', 'undefined'])
  out[JSON.stringify(id)] = describe(() => document.createElement('canvas').getContext(id));
out['null value'] = describe(() => document.createElement('canvas').getContext(null));
out['undefined value'] = describe(() => document.createElement('canvas').getContext(undefined));
out['number value'] = describe(() => document.createElement('canvas').getContext(2));
out['no argument'] = describe(() => document.createElement('canvas').getContext());
out['symbol value'] = describe(() => document.createElement('canvas').getContext(Symbol('webgl')));
out['options getter throws, unknown id'] = describe(() => document.createElement('canvas').getContext('bogus', {get alpha() { throw new Error('read'); }}));
out['detached canvas, unknown id twice'] = describe(() => { const c = document.createElement('canvas'); c.getContext('x'); return c.getContext('x'); });
out['receiver check'] = describe(() => HTMLCanvasElement.prototype.getContext.call(document.body, 'bogus'));
out['getContext.length'] = HTMLCanvasElement.prototype.getContext.length;
// The github.com feature test, as shipped (landing-pages chunk): it must not throw.
out['github webgl test'] = describe(() => {
  const e = document.createElement('canvas');
  const t = e.getContext('webgl') || e.getContext('experimental-webgl');
  return typeof t === 'object' ? (t === null ? null : !!(t && t instanceof WebGLRenderingContext)) : t;
});
return out;
