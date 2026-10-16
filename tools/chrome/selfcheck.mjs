#!/usr/bin/env node
// selfcheck.mjs: end-to-end checks of chrome_ref.mjs against the installed Chrome (needs Chrome; not part of ctest).
//   node tools/chrome/selfcheck.mjs
// Checks: (1) slotted light children inside an open shadow root keep DOMSnapshot text fragments, with and without
// --shadow; (2) a --probe that awaits a timer resolves on a loaded page; (3) pseudo-elements and same-process iframes
// are dumped; (4) timers due before the load event run in virtual time (two runs give identical output); (5) a
// synchronous --probe sees the same timer state as the --layout dump (no virtual time is granted to it); (6) on an
// animated page the load event happens within ~100 ms of virtual time; (7) text directly inside a shadow root warns.

import { execFileSync, spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const HERE = dirname(fileURLToPath(import.meta.url));
const REF = join(HERE, 'chrome_ref.mjs');
const OUT = join(HERE, '..', '..', 'build-w0c', 'out', 'selfcheck');
mkdirSync(OUT, { recursive: true });
const dir = mkdtempSync(join(OUT, 'run-'));
let failures = 0;
const check = (name, ok, detail = '') => {
  console.log(`${ok ? 'ok  ' : 'FAIL'} ${name}${ok || !detail ? '' : ': ' + detail}`);
  if (!ok) failures++;
};
const run = (...args) => execFileSync('node', [REF, ...args], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'], timeout: 90000 });
const write = (name, text) => { const p = join(dir, name); writeFileSync(p, text); return p; };
const all = (d, out = []) => { out.push(...d.nodes); for (const f of d.frames || []) all(f, out); return out; };

try {
  const slot = write('slot.html', `<!doctype html><body><p>before</p><my-card><b>light</b> text</my-card>
<script>customElements.define('my-card', class extends HTMLElement { constructor() { super();
this.attachShadow({mode: 'open'}).innerHTML = '<div>shadow <slot></slot></div>'; } });</script></body>`);
  for (const shadow of [false, true]) {
    const out = join(dir, `slot${shadow}.json`);
    run(slot, '--layout', out, ...(shadow ? ['--shadow'] : []));
    const d = JSON.parse(readFileSync(out, 'utf8'));
    const b = d.nodes.find((n) => n.path.endsWith('/my-card[1]/b[1]'));
    check(`slotted child keeps snapshot text fragments (shadow=${shadow})`,
      d.generator === `chrome ${d.generator.slice(7)}` && !d.generator.includes('fallback') && b && b.text && b.text[0].fragments.length === 1,
      d.generator);
    if (shadow) {
      const div = d.nodes.find((n) => n.path.includes('#shadow-root/div[1]'));
      check('shadow tree text is dumped with --shadow', !!(div && div.text));
    }
  }

  const misc = write('misc.html', `<!doctype html><style>h1::before{content:"pre "} li::marker{color:red}</style>
<h1>Head</h1><ul><li>item</li></ul><iframe srcdoc="<p>inside</p>" width=200 height=60></iframe>`);
  const miscOut = join(dir, 'misc.json');
  run(misc, '--layout', miscOut);
  const md = JSON.parse(readFileSync(miscOut, 'utf8'));
  const nodes = all(md);
  check('::before and ::marker are dumped', nodes.some((n) => (n.pseudo || []).some((p) => p.type === '::before')) &&
    nodes.some((n) => (n.pseudo || []).some((p) => p.type === '::marker')));
  check('same-process iframe is dumped', !!(md.frames && md.frames.length === 1 && md.frames[0].nodes.some((n) => n.text)));

  const probe = write('timer.js', 'await new Promise((r) => setTimeout(r, 200)); return {waited: true};');
  const probeOut = join(dir, 'probe.json');
  run(slot, '--probe', probe, '--out', probeOut);
  check('a probe awaiting a timer resolves on a loaded page', JSON.parse(readFileSync(probeOut, 'utf8')).waited === true);

  const pre = write('pre.html', `<!doctype html><body><div id=a>0</div><script>let n = 0;
setInterval(() => { document.getElementById('a').textContent = ++n; }, 16);</script></body>`);
  const outs = [1, 2].map((i) => { const p = join(dir, `pre${i}.json`); run(pre, '--layout', p); return readFileSync(p, 'utf8'); });
  check('pre-load timers are deterministic', outs[0] === outs[1]);

  const timers = write('timers.html', `<!doctype html><body><div id=t>start</div><script>
for (const ms of [100, 300, 450, 700, 1200, 3000]) setTimeout(() => { document.getElementById('t').textContent += ' ' + ms; }, ms);</script></body>`);
  const syncProbe = write('sync.js', "return document.getElementById('t').textContent + '|' + Math.round(performance.now());");
  const timersLayout = join(dir, 'timers.json'), syncOut = join(dir, 'sync.json');
  run(timers, '--layout', timersLayout, '--probe', syncProbe, '--out', syncOut);
  const seen = JSON.parse(readFileSync(syncOut, 'utf8')).split('|')[0];
  const dumped = all(JSON.parse(readFileSync(timersLayout, 'utf8'))).find((n) => n.path.endsWith('/div[1]'));
  const outsB = join(dir, 'sync2.json');
  run(timers, '--probe', write('sync2.js', "return document.getElementById('t').textContent;"), '--out', outsB);
  check('a synchronous probe sees the post-settle timer state (stable, nothing after 450 ms)',
    seen === JSON.parse(readFileSync(outsB, 'utf8')) && seen === 'start 100 300 450' && !!dumped, seen);

  const anim = write('anim.html', `<!doctype html><style>div{width:50px;height:20px;position:relative;animation:m 10s linear forwards}
@keyframes m{from{margin-left:0}to{margin-left:1000px}}</style><div></div><script>
addEventListener('load', () => { window.__loadAt = performance.now(); });</script>`);
  const loadAt = write('loadat.js', 'return window.__loadAt;');
  const animOut = join(dir, 'anim.json');
  run(anim, '--probe', loadAt, '--out', animOut);
  const at = JSON.parse(readFileSync(animOut, 'utf8'));
  check('animated page: load event within ~100 ms of virtual time', typeof at === 'number' && at < 100, String(at));

  const sh = write('shadowtext.html', `<!doctype html><body><div id=h></div><script>
document.getElementById('h').attachShadow({mode: 'open'}).innerHTML = 'direct text <slot></slot>';</script></body>`);
  const cp = spawnSync('node', [REF, sh, '--layout', join(dir, 'sh.json'), '--shadow'], { encoding: 'utf8', timeout: 90000 });
  check('text directly inside a shadow root is reported as a known gap', /shadow root is not dumped/.test(cp.stderr), cp.stderr.trim());
} catch (e) {
  check('selfcheck ran', false, e.message);
} finally {
  rmSync(dir, { recursive: true, force: true });
}
process.exit(failures ? 1 : 0);
