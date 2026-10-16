#!/usr/bin/env node
// selfcheck.mjs: end-to-end checks of chrome_ref.mjs against the installed Chrome (needs Chrome; not part of ctest).
//   node tools/chrome/selfcheck.mjs
// Checks: (1) slotted light children inside an open shadow root keep DOMSnapshot text fragments, with and without
// --shadow; (2) a --probe that awaits a timer resolves on a loaded page; (3) pseudo-elements and same-process iframes
// are dumped; (4) timers due before the load event run in virtual time (two runs give identical output).

import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const REF = join(dirname(fileURLToPath(import.meta.url)), 'chrome_ref.mjs');
const dir = mkdtempSync(join(tmpdir(), 'cref-selfcheck-'));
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
} catch (e) {
  check('selfcheck ran', false, e.message);
} finally {
  rmSync(dir, { recursive: true, force: true });
}
process.exit(failures ? 1 : 0);
