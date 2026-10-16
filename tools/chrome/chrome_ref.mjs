#!/usr/bin/env node
// chrome_ref.mjs: the Chrome reference producer for cpp_html (ARCHITECTURE.md sections 8.5 and 14).
// Node >= 22, no npm dependencies. Chrome is driven over CDP with the built-in WebSocket.
//
//   node tools/chrome/chrome_ref.mjs <url|path> [-o ref.png] [--layout ref.json] [--width 1280] [--height 720]
//        [--dpr 1] [--full-page] [--no-js] [--timeout 10] [--settle-ms 500] [--freeze-animations]
//        [--color-scheme light|dark] [--reduced-motion] [--style-props a,b,c] [--no-style] [--no-text] [--shadow]
//        [--fonts] [--real-time] [--user-agent UA] [--probe probe.js --out result.json] [--input events.json]
//        [--deterministic] [--log-level error|warn|info] [--batch <dir>]
//
// --fonts: per element that has its own text entries, CSS.getPlatformFontsForNode. In Chrome 155 this counts the glyphs of
//   the element's whole flat subtree: descendant elements' text and pseudo-element text (::marker, ::before) are
//   included, so an element with <b> children lists the bold face too. Elements with only descendant or pseudo text
//   get no entry. (ARCHITECTURE 14.2 says "fonts used by the element's text fragments"; contract change requested.)
//
// Exit codes: 0 ok, 1 load failure or other error, 2 usage, 3 timeout (outputs are still written).
//
// --batch <dir> writes <name>.ref.png and <name>.ref.json next to every <name>.html under <dir>.
// --probe: the file is a function body (it may `await` and `return` a JSON-serialisable value); it runs after the
//   settle rule. Without a page argument it runs on about:blank, or on <name>.html next to <name>.js when present.
// --input: a JSON array of CDP-shaped events, e.g. {"type":"mouseMoved","x":10,"y":20},
//   {"type":"mousePressed","x":10,"y":20,"button":"left","clickCount":1}, {"type":"keyDown","key":"a","text":"a"},
//   plus {"type":"wait","ms":100}. Mouse types go to Input.dispatchMouseEvent, key types to Input.dispatchKeyEvent;
//   other fields are passed through. After the events the settle rule runs again.
//
// Settle rule (ARCHITECTURE.md 8.5): load event; then a virtual-time budget of --settle-ms with
// Emulation.setVirtualTimePolicy({policy: "pauseIfNetworkFetchesPending"}) (timers due inside the window fire, virtual
// time stands still while fetches are pending); then no in-flight request (Network.* events); then fonts ready and
// two requestAnimationFrame round-trips. --real-time sleeps in wall-clock time instead of using virtual time.
// Virtual time is enabled before the navigation (1 s budgets, re-granted until the load event), so timers due before
// the load event run in virtual time as in the engine. Known limits: out-of-process (cross-site)
// iframes are not dumped; the text-offset rules are recorded in layout_dump.js.

import { execFileSync } from 'node:child_process';
import { mkdirSync, readdirSync, readFileSync, writeFileSync, existsSync, statSync } from 'node:fs';
import { basename, dirname, extname, join, resolve, relative } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { launchChrome } from './cdp.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const LAYOUT_DUMP_SRC = readFileSync(join(HERE, 'layout_dump.js'), 'utf8');

export const DEFAULT_STYLE_PROPS = ['display', 'position', 'float', 'clear', 'box-sizing', 'width', 'height',
  'margin-top', 'margin-right', 'margin-bottom', 'margin-left', 'padding-top', 'padding-right', 'padding-bottom',
  'padding-left', 'border-top-width', 'border-right-width', 'border-bottom-width', 'border-left-width',
  'writing-mode', 'direction', 'color', 'background-color', 'font-family', 'font-size', 'font-weight', 'font-style',
  'line-height', 'text-align', 'white-space', 'visibility', 'opacity', 'z-index', 'overflow-x', 'overflow-y',
  'transform'];

// Injected into every new document (and frame) before page scripts run.
const INIT_SCRIPT = (deterministic) => `(() => {
  try {
    const s = new CSSStyleSheet();
    s.replaceSync('* { caret-color: transparent !important }');
    document.adoptedStyleSheets = [...document.adoptedStyleSheets, s];
  } catch (e) {}
  ${deterministic ? `{ let a = 0x9E3779B9; Math.random = () => { a = (a + 0x6D2B79F5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }` : ''}
})();`;

class UsageError extends Error {}

function usage() {
  return 'usage: node tools/chrome/chrome_ref.mjs <url|path> [-o ref.png] [--layout ref.json] [--width N] [--height N]\n' +
    '       [--dpr N] [--full-page] [--no-js] [--timeout S] [--settle-ms N] [--freeze-animations]\n' +
    '       [--color-scheme light|dark] [--reduced-motion] [--style-props a,b] [--no-style] [--no-text] [--shadow]\n' +
    '       [--fonts] [--real-time] [--user-agent UA] [--probe probe.js --out result.json] [--input events.json]\n' +
    '       [--deterministic] [--log-level error|warn|info] [--batch <dir>]\n';
}

export function parseArgs(argv) {
  const o = {
    src: null, png: null, layout: null, width: 1280, height: 720, dpr: 1, fullPage: false, noJs: false, timeout: 10,
    settleMs: 500, freeze: false, colorScheme: 'light', reducedMotion: false, styleProps: DEFAULT_STYLE_PROPS,
    noStyle: false, noText: false, shadow: false, fonts: false, realTime: false, userAgent: null, probe: null,
    out: null, input: null, deterministic: false, logLevel: 'warn', batch: null,
  };
  const need = (i, name) => {
    if (i + 1 >= argv.length) throw new UsageError(`${name} needs a value`);
    return argv[i + 1];
  };
  const num = (v, name) => {
    const n = Number(v);
    if (!Number.isFinite(n) || n < 0) throw new UsageError(`${name} needs a non-negative number, got "${v}"`);
    return n;
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    switch (a) {
      case '-o': o.png = need(i++, a); break;
      case '--layout': o.layout = need(i++, a); break;
      case '--width': o.width = Math.round(num(need(i++, a), a)); break;
      case '--height': o.height = Math.round(num(need(i++, a), a)); break;
      case '--dpr': o.dpr = num(need(i++, a), a) || 1; break;
      case '--full-page': o.fullPage = true; break;
      case '--no-js': o.noJs = true; break;
      case '--timeout': o.timeout = num(need(i++, a), a); break;
      case '--settle-ms': o.settleMs = num(need(i++, a), a); break;
      case '--freeze-animations': o.freeze = true; break;
      case '--color-scheme': {
        o.colorScheme = need(i++, a);
        if (o.colorScheme !== 'light' && o.colorScheme !== 'dark') throw new UsageError('--color-scheme is light or dark');
        break;
      }
      case '--reduced-motion': o.reducedMotion = true; break;
      case '--style-props': o.styleProps = need(i++, a).split(',').map((s) => s.trim()).filter(Boolean); break;
      case '--no-style': o.noStyle = true; break;
      case '--no-text': o.noText = true; break;
      case '--shadow': o.shadow = true; break;
      case '--fonts': o.fonts = true; break;
      case '--real-time': o.realTime = true; break;
      case '--user-agent': o.userAgent = need(i++, a); break;
      case '--probe': o.probe = need(i++, a); break;
      case '--out': o.out = need(i++, a); break;
      case '--input': o.input = need(i++, a); break;
      case '--deterministic': o.deterministic = true; break;
      case '--log-level': o.logLevel = need(i++, a); break;
      case '--batch': o.batch = need(i++, a); break;
      case '-h': case '--help': throw new UsageError('');
      default:
        if (a.startsWith('-') && a !== '-') throw new UsageError(`unknown option ${a}`);
        if (o.src !== null) throw new UsageError(`unexpected extra argument ${a}`);
        o.src = a;
    }
  }
  if (o.batch) {
    if (o.src || o.png || o.layout || o.probe) throw new UsageError('--batch takes no page, -o, --layout or --probe');
  } else if (o.probe) {
    if (!o.out) throw new UsageError('--probe needs --out <result.json>');
  } else if (!o.src) {
    throw new UsageError('missing <url|path>');
  }
  if (o.out && !o.probe) throw new UsageError('--out is only used with --probe');
  return o;
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function ensureDir(file) { mkdirSync(dirname(resolve(file)), { recursive: true }); }

// Reference URLs use the primary checkout's path so a reference generated in a worktree equals the one on main.
function canonicalUrl(url) {
  try {
    if (!url.startsWith('file:')) return url;
    const repo = resolve(HERE, '..', '..');
    const common = execFileSync('git', ['-C', repo, 'rev-parse', '--path-format=absolute', '--git-common-dir'],
      { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] }).trim();
    const primary = dirname(common);
    const path = decodeURIComponent(new URL(url).pathname);
    if (primary !== repo && path.startsWith(repo + '/')) return pathToFileURL(primary + path.slice(repo.length)).href;
  } catch {}
  return url;
}

function toUrl(src) {
  if (/^[a-zA-Z][a-zA-Z0-9+.-]+:/.test(src)) return src;
  return pathToFileURL(resolve(src)).href;
}

function waitUntil(cond, timeoutMs, pollMs = 10) {
  return new Promise((res, rej) => {
    const start = Date.now();
    const tick = () => {
      if (cond()) return res();
      if (Date.now() - start > timeoutMs) return rej(new Error('timeout'));
      setTimeout(tick, pollMs);
    };
    tick();
  });
}

// ----------------------------------------------------------------------------------------------------------------
// Output

const compact = (v) => JSON.stringify(v);

// Compact JSON with one node per line (ARCHITECTURE.md 14.2).
function serializeDocument(d, indentFrames) {
  const head = [];
  for (const [k, v] of Object.entries(d)) {
    if (k === 'nodes' || k === 'frames') continue;
    head.push(`${compact(k)}:${compact(v)}`);
  }
  let s = `{${head.join(',')},"nodes":[\n${d.nodes.map(compact).join(',\n')}\n]`;
  if (d.frames && d.frames.length) s += `,"frames":[\n${d.frames.map((f) => serializeDocument(f)).join(',\n')}\n]`;
  return s + '}';
}

// ----------------------------------------------------------------------------------------------------------------
// One page

async function renderPage(chrome, o, src, outPng, outLayout, probeBody, outProbe) {
  const page = await chrome.newPage();
  const st = { inflight: new Set(), contexts: new Map(), loaded: new Set(), timedOut: false,
    deadline: Date.now() + o.timeout * 1000, warnings: [] };
  const left = () => Math.max(100, st.deadline - Date.now());
  const warn = (m) => { if (o.logLevel !== 'error') process.stderr.write(`chrome_ref: warning: ${m}\n`); };
  try {
    page.on('Network.requestWillBeSent', (e) => st.inflight.add(e.requestId));
    page.on('Network.loadingFinished', (e) => st.inflight.delete(e.requestId));
    page.on('Network.loadingFailed', (e) => st.inflight.delete(e.requestId));
    page.on('Runtime.executionContextCreated', ({ context }) => {
      if (context.auxData && context.auxData.isDefault && context.auxData.frameId) {
        st.contexts.set(context.auxData.frameId, context.id);
      }
    });
    page.on('Runtime.executionContextsCleared', () => st.contexts.clear());
    page.on('Page.lifecycleEvent', (e) => { if (e.name === 'load') st.loaded.add(e.frameId); });
    page.on('Page.frameNavigated', (e) => { if (o.freeze && !e.frame.parentId) page.send('Animation.setPlaybackRate', { playbackRate: 0 }).catch(() => {}); });

    await page.send('Page.enable');
    await page.send('Page.setLifecycleEventsEnabled', { enabled: true });
    await page.send('Network.enable');
    await page.send('Runtime.enable');
    await page.send('DOM.enable');
    if (o.freeze) await page.send('Animation.enable');
    await page.send('Emulation.setDeviceMetricsOverride', {
      width: o.width, height: o.height, deviceScaleFactor: o.dpr, mobile: false,
      screenWidth: o.width, screenHeight: o.height,
    });
    await page.send('Emulation.setEmulatedMedia', { features: [
      { name: 'prefers-color-scheme', value: o.colorScheme },
      { name: 'prefers-reduced-motion', value: o.reducedMotion ? 'reduce' : 'no-preference' },
    ] });
    if (o.userAgent) await page.send('Emulation.setUserAgentOverride', { userAgent: o.userAgent });
    await page.send('Page.addScriptToEvaluateOnNewDocument', { source: INIT_SCRIPT(o.deterministic) });
    if (o.noJs) await page.send('Emulation.setScriptExecutionDisabled', { value: true });

    // Navigate and wait for the load event.
    const url = src ? toUrl(src) : 'about:blank';
    let mainFrame = null;
    if (src) {
      // Virtual time runs from document creation (ARCHITECTURE.md 8.5): timers due before the load event fire in
      // virtual time too. Virtual time stands still while fetches are pending. The budget is small (50 ms, re-granted on
      // expiry until the load event) so virtual time can never run far ahead of the document.
      if (!o.realTime) {
        const grantLoad = () => page.send('Emulation.setVirtualTimePolicy',
          { policy: 'pauseIfNetworkFetchesPending', budget: 50 }).catch(() => {});
        page.on('Emulation.virtualTimeBudgetExpired', () => { if (!(mainFrame && st.loaded.has(mainFrame))) grantLoad(); });
        await grantLoad();
      }
      const nav = await page.send('Page.navigate', { url });
      if (nav.errorText) throw new Error(`cannot load ${url}: ${nav.errorText}`);
      mainFrame = nav.frameId;
      try { await waitUntil(() => st.loaded.has(mainFrame), left()); } catch { st.timedOut = true; warn('load event timeout'); }
    } else {
      const tree = await page.send('Page.getFrameTree');
      mainFrame = tree.frameTree.frame.id;
    }
    if (src && !o.realTime) {
      // Stop the pre-load budget and let a budget-expired event that was already in flight arrive, so it cannot be
      // mistaken for the end of the settle window below.
      await page.send('Emulation.setVirtualTimePolicy', { policy: 'pause' }).catch(() => {});
      await sleep(30);
    }
    if (o.freeze) await page.send('Animation.setPlaybackRate', { playbackRate: 0 }).catch(() => {});

    const evalIn = async (expression, extra = {}) => {
      const r = await page.send('Runtime.evaluate', { expression, returnByValue: true, ...extra }, 60000);
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
      return r.result.value;
    };

    const settle = async (ms) => {
      try {
        if (o.realTime) {
          await sleep(ms);
        } else {
          // Virtual time is paused here, so performance.now() is the virtual clock. A budget-expired event that does not
          // come with the full window elapsed is a stale one: wait for the next.
          const now = async () => (await evalIn('performance.now()').catch(() => null)) ?? 0;
          const t0 = await now();
          let expired = page.waitFor('Emulation.virtualTimeBudgetExpired', null, left());
          await page.send('Emulation.setVirtualTimePolicy', { policy: 'pauseIfNetworkFetchesPending', budget: ms });
          for (;;) {
            await expired;
            if ((await now()) >= t0 + ms - 1) break;
            expired = page.waitFor('Emulation.virtualTimeBudgetExpired', null, left());
            await page.send('Emulation.setVirtualTimePolicy', { policy: 'pauseIfNetworkFetchesPending', budget: ms });
          }
        }
        await waitUntil(() => st.inflight.size === 0, left());
        await evalIn(`(async () => { try { await document.fonts.ready; } catch (e) {}
          await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r))); })()`,
          { awaitPromise: true }).catch(() => {});
      } catch (e) {
        st.timedOut = true;
        warn(`settle: ${e.message}`);
      }
    };
    if (src) await settle(o.settleMs);

    if (o.input) {
      const events = JSON.parse(readFileSync(o.input, 'utf8'));
      for (const ev of events) {
        const { type } = ev;
        if (type === 'wait') { await settle(ev.ms || 0); continue; }
        if (/^mouse/.test(type)) await page.send('Input.dispatchMouseEvent', { button: 'none', ...ev });
        else if (/^(keyDown|keyUp|rawKeyDown|char)$/.test(type)) await page.send('Input.dispatchKeyEvent', ev);
        else throw new Error(`--input: unsupported event type "${type}"`);
      }
      await settle(o.settleMs);
    }

    if (o.freeze) {
      await evalIn(`for (const s of document.getElementsByTagNameNS('http://www.w3.org/2000/svg', 'svg')) {
        if (s.pauseAnimations) { s.pauseAnimations(); s.setCurrentTime(0); } }`).catch(() => {});
    }

    if (probeBody !== null) {
      // The probe sees the page exactly as the --layout dump does (ARCHITECTURE.md 14.3): virtual time is NOT advanced
      // for a probe that finishes synchronously. Only when the probe's promise is still pending after a few microtask
      // turns is virtual time granted, in small budgets (re-granted on every expiry) so setTimeout/transition/animation
      // promises resolve; it is paused again afterwards.
      const fail = (d) => new Error('probe failed: ' + (d.exception?.description || d.text));
      const started = await page.send('Runtime.evaluate', {
        expression: `(async function () {\n${probeBody}\n})()`, returnByValue: false,
      }, 60000);
      if (started.exceptionDetails) throw fail(started.exceptionDetails);
      const promiseObjectId = started.result.objectId;
      let probing = true;
      let offBudget = () => {};
      let r;
      try {
        let state = 'pending';
        if (!o.realTime) {
          const s = await page.send('Runtime.callFunctionOn', {
            objectId: promiseObjectId, returnByValue: true, awaitPromise: true,
            functionDeclaration: `function () { let s = 'pending'; this.then(() => { s = 'done'; }, () => { s = 'done'; });
              let p = Promise.resolve(); for (let i = 0; i < 8; i++) p = p.then(() => 0); return p.then(() => s); }`,
          }, 60000);
          if (s.exceptionDetails) throw fail(s.exceptionDetails);
          state = s.result.value;
        }
        if (!o.realTime && state === 'pending') {
          const grant = () => page.send('Emulation.setVirtualTimePolicy',
            { policy: 'pauseIfNetworkFetchesPending', budget: 50 }).catch(() => {});
          offBudget = page.on('Emulation.virtualTimeBudgetExpired', () => { if (probing) grant(); });
          await grant();
        }
        r = await page.send('Runtime.awaitPromise', { promiseObjectId, returnByValue: true }, left() + 30000);
      } finally {
        probing = false;
        offBudget();
        if (!o.realTime) await page.send('Emulation.setVirtualTimePolicy', { policy: 'pause' }).catch(() => {});
        await page.send('Runtime.releaseObject', { objectId: promiseObjectId }).catch(() => {});
      }
      if (r.exceptionDetails) throw fail(r.exceptionDetails);
      ensureDir(outProbe);
      writeFileSync(outProbe, JSON.stringify(r.result.value === undefined ? null : r.result.value, null, 2) + '\n');
    }

    if (outLayout) {
      const doc = await dumpLayout(page, st, o, chrome.version, canonicalUrl(url), mainFrame, warn);
      ensureDir(outLayout);
      writeFileSync(outLayout, serializeDocument(doc) + '\n');
    }

    if (outPng) {
      const params = { format: 'png', fromSurface: true };
      if (o.fullPage) {
        const m = await page.send('Page.getLayoutMetrics');
        const w = Math.max(o.width, Math.ceil(m.cssContentSize.width)), h = Math.max(o.height, Math.ceil(m.cssContentSize.height));
        params.captureBeyondViewport = true;
        params.clip = { x: 0, y: 0, width: w, height: h, scale: 1 };
      }
      const shot = await page.send('Page.captureScreenshot', params, 60000);
      ensureDir(outPng);
      writeFileSync(outPng, Buffer.from(shot.data, 'base64'));
    }
  } finally {
    await chrome.browser.send('Target.closeTarget', { targetId: page.targetId }).catch(() => {});
  }
  return st.timedOut;
}

// ----------------------------------------------------------------------------------------------------------------
// Layout dump: layout_dump.js (elements) + DOMSnapshot (text fragments, pseudo-elements, frames) + CSS (fonts)

const r64 = (v) => Math.round(v * 64) / 64;
const shiftBox = (b, ox, oy) => (b ? [r64(b[0] + ox), r64(b[1] + oy), b[2], b[3]] : b);

// Index the arrays of one DOMSnapshot document.
function indexSnapshot(snap, doc) {
  const S = (i) => (i >= 0 ? snap.strings[i] : null);
  const n = doc.nodes;
  const count = n.nodeName.length;
  const mapOf = (rare) => {
    const m = new Map();
    if (rare) rare.index.forEach((ix, i) => m.set(ix, rare.value[i]));
    return m;
  };
  const pseudo = mapOf(n.pseudoType), shadowType = mapOf(n.shadowRootType), contentDoc = mapOf(n.contentDocumentIndex);
  const pseudoId = mapOf(n.pseudoIdentifier);
  const children = Array.from({ length: count }, () => []);
  for (let i = 0; i < count; i++) if (n.parentIndex[i] >= 0) children[n.parentIndex[i]].push(i);
  const layoutOf = new Map();
  doc.layout.nodeIndex.forEach((ni, li) => layoutOf.set(ni, li));
  // Text boxes per snapshot node.
  const boxes = new Map();
  const tb = doc.textBoxes;
  for (let i = 0; i < tb.layoutIndex.length; i++) {
    const ni = doc.layout.nodeIndex[tb.layoutIndex[i]];
    if (!boxes.has(ni)) boxes.set(ni, []);
    boxes.get(ni).push({ bounds: tb.bounds[i], start: tb.start[i], length: tb.length[i] });
  }
  return {
    S, count, type: n.nodeType, parentOf: n.parentIndex, name: n.nodeName.map(S), value: n.nodeValue.map(S), backend: n.backendNodeId,
    pseudo: new Map([...pseudo].map(([k, v]) => [k, S(v)])), shadowType: new Map([...shadowType].map(([k, v]) => [k, S(v)])),
    pseudoId: new Map([...pseudoId].map(([k, v]) => [k, S(v)])), contentDoc, children, layoutOf, boxes, doc,
    layoutText: (ni) => { const li = layoutOf.get(ni); return li === undefined ? null : S(doc.layout.text[li]); },
    layoutBounds: (ni) => { const li = layoutOf.get(ni); return li === undefined ? null : doc.layout.bounds[li]; },
    frameId: S(doc.frameId),
  };
}

// DOMSnapshot flags every node of a shadow tree with the root's type. It parents slotted (assigned) light nodes under
// their <slot>, not under their DOM parent, so the snapshot tree shape is NOT the DOM tree. The snapshot is therefore
// never aligned by shape: every node that matters is resolved from its backendNodeId to the live DOM node
// (DOM.resolveNode) and mapped to the layout_dump.js element index and childNodes position by layout_dump.js locate().
const isPseudoEl = (ix, c) => ix.type[c] === 1 && ix.pseudo.has(c);
const SKIPPED_PSEUDO = /^(scrollbar|scroll-corner|resizer)/;

async function dumpLayout(page, st, o, version, url, mainFrameId, warn) {
  let snap = null;
  try {
    snap = await page.send('DOMSnapshot.captureSnapshot', { computedStyles: [], includeDOMRects: true }, 60000);
  } catch (e) {
    warn(`DOMSnapshot failed (${e.message}); using the per-grapheme Range fallback`);
  }
  let generator = `chrome ${version}`;
  const useRange = !o.noText && !snap;
  if (useRange) generator += ' (range-text fallback)';

  const optsFor = (rangeText) => ({ styleProps: o.styleProps, noStyle: o.noStyle, shadow: o.shadow, rangeText });
  const topSx = await page.send('Runtime.evaluate', { expression: '[scrollX, scrollY]', returnByValue: true });
  const [topScrollX, topScrollY] = topSx.result.value;
  const ixs = snap ? snap.documents.map((d) => indexSnapshot(snap, d)) : [];

  // Fonts need DOM node ids: establish the DOM first.
  let fontsReady = false;
  if (o.fonts) {
    try {
      await page.send('CSS.enable');
      await page.send('DOM.getDocument', { depth: 0 });
      fontsReady = true;
    } catch (e) { warn(`fonts: ${e.message}`); }
  }

  async function buildDoc(frameId, ix, ox, oy) {
    const ctx = st.contexts.get(frameId);
    if (ctx === undefined) throw new Error(`no execution context for frame ${frameId}`);
    const holder = await page.send('Runtime.evaluate', { expression: LAYOUT_DUMP_SRC, contextId: ctx });
    if (holder.exceptionDetails) throw new Error('layout_dump.js: ' + holder.exceptionDetails.text);
    const objectId = holder.result.objectId;
    const callWith = async (fn, args) => {
      const r = await page.send('Runtime.callFunctionOn', { objectId, functionDeclaration: fn,
        arguments: args, returnByValue: true }, 60000);
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
      return r.result.value;
    };
    const call = (fn, args) => callWith(fn, args.map((value) => ({ value })));
    const js = await call('function (o) { return this.dump(o); }', [optsFor(useRange)]);
    const frames = [];
    const probes = [];
    const fontWork = [];
    const nodes = js.nodes;

    if (ix) {
      // 1. Candidates: text nodes with boxes, elements with pseudo-elements that have boxes, iframe owners.
      const firstLetter = new Map(); // text snapshot index -> boxes of the preceding ::first-letter pseudo
      const pseudoOwners = [];
      const frameOwners = [];
      for (let e = 0; e < ix.count; e++) {
        if (ix.type[e] !== 1 || ix.pseudo.has(e)) continue;
        const all = ix.children[e];
        let emits = false;
        all.forEach((c, pos) => {
          if (!isPseudoEl(ix, c)) return;
          const kind = ix.pseudo.get(c);
          if (kind === 'first-letter') {
            const nextText = all.slice(pos + 1).find((d) => ix.type[d] === 3);
            if (nextText !== undefined) firstLetter.set(nextText, ix.boxes.get(c) || []);
          }
          if (!SKIPPED_PSEUDO.test(kind) && ix.layoutBounds(c)) emits = true;
        });
        if (emits && !o.noText) pseudoOwners.push(e);
        if (ix.contentDoc.has(e)) frameOwners.push(e);
      }
      const textCands = [];
      if (!o.noText) {
        for (let c = 0; c < ix.count; c++) {
          if (ix.type[c] === 3 && !isPseudoEl(ix, ix.parentOf[c]) && ((ix.boxes.get(c) || []).length || firstLetter.has(c))) textCands.push(c);
        }
      }
      const cands = [...textCands, ...pseudoOwners, ...frameOwners];

      // 2. Resolve every candidate to its live DOM node and locate it in the layout_dump.js element list.
      const located = new Map(); // snapshot index -> [elementIndex, childIndex, dataLength]
      const CHUNK = 256;
      for (let from = 0; from < cands.length; from += CHUNK) {
        const part = cands.slice(from, from + CHUNK);
        const refs = await Promise.all(part.map((si) => page.send('DOM.resolveNode',
          { backendNodeId: ix.backend[si], objectGroup: 'cref-locate' }).then((r) => r.object, () => null)));
        const live = part.map((si, i) => ({ si, ref: refs[i] })).filter((x) => x.ref && x.ref.objectId);
        if (!live.length) continue;
        try {
          const res = await callWith('function (...n) { return this.locate(n); }', live.map((x) => ({ objectId: x.ref.objectId })));
          live.forEach((x, i) => { if (res[i]) located.set(x.si, res[i]); });
        } catch (e) { warn(`locating DOM nodes: ${e.message}`); }
      }
      await page.send('Runtime.releaseObjectGroup', { objectGroup: 'cref-locate' }).catch(() => {});

      // 3. Text fragments.
      const textByK = new Map();
      for (const c of textCands) {
        const loc = located.get(c);
        if (loc && loc[1] === -2 && o.shadow) warn(`${nodes[loc[0]].path}: text directly inside the shadow root is not dumped (known gap)`);
        if (!loc || loc[1] < 0) continue; // the parent element is not part of this dump (shadow tree without --shadow)
        const [k, childIndex, domLength] = loc;
        const data = ix.value[c] || '';
        if (domLength !== data.length) { warn(`${nodes[k].path}: text length differs between DOM and DOMSnapshot`); continue; }
        const own = ix.boxes.get(c) || [];
        const prefix = firstLetter.get(c) || [];
        const lt = ix.layoutText(c);
        let shift = 0;
        if (lt !== null && lt !== data) shift = data.endsWith(lt) ? data.length - lt.length : (lt.length === data.length ? 0 : null);
        const frags = [];
        const make = (b, s) => [r64(b.bounds[0] + ox), r64(b.bounds[1] + oy), r64(b.bounds[2]), r64(b.bounds[3]), s, s + b.length];
        for (const b of prefix) frags.push(make(b, b.start));
        const needProbe = [];
        own.forEach((b) => {
          if (shift === null) { frags.push(make(b, b.start)); needProbe.push(frags.length - 1); }
          else frags.push(make(b, b.start + shift));
        });
        const entry = { child: childIndex, length: data.length, fragments: frags };
        if (!textByK.has(k)) textByK.set(k, []);
        textByK.get(k).push(entry);
        if (needProbe.length) probes.push({ k, childIndex, entry, idx: needProbe });
      }
      for (const [k, list] of textByK) {
        list.sort((a, b) => a.child - b.child);
        nodes[k].text = list;
        if (o.fonts) fontWork.push(k);
      }

      // 4. Pseudo-elements that have a box.
      for (const e of pseudoOwners) {
        const loc = located.get(e);
        if (!loc || loc[1] !== -1) continue;
        const list = [];
        for (const c of ix.children[e]) {
          if (!isPseudoEl(ix, c)) continue;
          const kind = ix.pseudo.get(c);
          if (SKIPPED_PSEUDO.test(kind)) continue;
          const b = ix.layoutBounds(c);
          if (!b) continue;
          const id = ix.pseudoId.get(c);
          const p = { type: `::${kind}${id ? `(${id})` : ''}`, box: [r64(b[0] + ox), r64(b[1] + oy), r64(b[2]), r64(b[3])] };
          p.text = kind === 'first-letter' ? [] : (ix.boxes.get(c) || []).map((t) =>
            [r64(t.bounds[0] + ox), r64(t.bounds[1] + oy), r64(t.bounds[2]), r64(t.bounds[3])]);
          list.push(p);
        }
        if (list.length) nodes[loc[0]].pseudo = (nodes[loc[0]].pseudo || []).concat(list);
      }

      // Resolve transformed-text offsets with Range probes.
      for (const p of probes) {
        const boxes = p.idx.map((i) => { const f = p.entry.fragments[i]; return [f[0] - ox, f[1] - oy, f[2], f[3]]; });
        const res = await call('function (a, b, c) { return this.probeOffsets(a, b, c); }', [p.k, p.childIndex, boxes]).catch(() => null);
        if (res) p.idx.forEach((fi, j) => { if (res[j]) { p.entry.fragments[fi][4] = res[j][0]; p.entry.fragments[fi][5] = res[j][1]; } });
      }

      // 5. Child frames (same-process iframes).
      for (const e of frameOwners) {
        const loc = located.get(e);
        const childIx = ixs[ix.contentDoc.get(e)];
        if (!loc || loc[1] !== -1 || !childIx) continue;
        const k = loc[0];
        try {
          const quad = (await page.send('DOM.getBoxModel', { backendNodeId: ix.backend[e] })).model.content;
          const cox = quad[0] + topScrollX, coy = quad[1] + topScrollY;
          const child = await buildDoc(childIx.frameId, childIx, cox, coy);
          frames.push({ ownerIndex: k, document: child.document, nodes: child.nodes, frames: child.frames });
        } catch (e2) { warn(`frame at ${nodes[k].path}: ${e2.message}`); }
      }
      frames.sort((a, b) => a.ownerIndex - b.ownerIndex);
    }

    // Offsets of this document into the top document (frames).
    if (ox || oy) {
      for (const node of nodes) {
        if (node.box) node.box = shiftBox(node.box, ox, oy);
        if (node.rects) node.rects = node.rects.map((r) => shiftBox(r, ox, oy));
        if (useRange) {
          for (const t of node.text || []) t.fragments = t.fragments.map((f) => [...shiftBox(f, ox, oy), f[4], f[5]]);
        }
      }
    }

    // Fonts (CSS.getPlatformFontsForNode, which in Chrome also counts descendant and pseudo-element text).
    if (fontsReady && fontWork.length) {
      try {
        for (const k of fontWork) {
          const el = await page.send('Runtime.callFunctionOn', { objectId, functionDeclaration: 'function (i) { return this.element(i); }',
            arguments: [{ value: k }] });
          if (!el.result || !el.result.objectId) continue;
          const { nodeId } = await page.send('DOM.requestNode', { objectId: el.result.objectId }).catch(() => ({}));
          await page.send('Runtime.releaseObject', { objectId: el.result.objectId }).catch(() => {});
          if (!nodeId) continue;
          const r = await page.send('CSS.getPlatformFontsForNode', { nodeId }).catch(() => null);
          if (!r || !r.fonts.length) continue;
          nodes[k].fonts = r.fonts
            .map((f) => ({ family: f.familyName, postScriptName: f.postScriptName, glyphs: f.glyphCount }))
            .sort((a, b) => b.glyphs - a.glyphs || a.postScriptName.localeCompare(b.postScriptName));
        }
      } catch (e) { warn(`fonts: ${e.message}`); }
    }

    await page.send('Runtime.releaseObject', { objectId }).catch(() => {});
    return { document: js.document, styleProperties: js.styleProperties, nodes, frames };
  }

  const mainIx = ixs[0] || null;
  const top = await buildDoc(mainFrameId, mainIx, 0, 0);
  return {
    format: 'cpp_html-layout', version: 1, generator, url,
    viewport: { width: o.width, height: o.height, deviceScaleFactor: o.dpr },
    document: top.document, styleProperties: top.styleProperties, nodes: top.nodes,
    ...(top.frames.length ? { frames: top.frames } : {}),
  };
}

// ----------------------------------------------------------------------------------------------------------------

function findHtml(dir) {
  const out = [];
  for (const name of readdirSync(dir).sort()) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) out.push(...findHtml(p));
    else if (extname(name) === '.html') out.push(p);
  }
  return out;
}

async function main() {
  let o;
  try {
    o = parseArgs(process.argv.slice(2));
  } catch (e) {
    if (!(e instanceof UsageError)) throw e;
    if (e.message) process.stderr.write(`chrome_ref: ${e.message}\n`);
    process.stderr.write(usage());
    return 2;
  }
  const jobs = [];
  if (o.batch) {
    if (!existsSync(o.batch) || !statSync(o.batch).isDirectory()) {
      process.stderr.write(`chrome_ref: ${o.batch} is not a directory\n`);
      return 2;
    }
    for (const f of findHtml(o.batch)) {
      const stem = f.slice(0, -'.html'.length);
      jobs.push({ src: f, png: `${stem}.ref.png`, layout: `${stem}.ref.json`, probe: null, out: null });
    }
    if (!jobs.length) { process.stderr.write(`chrome_ref: no .html files under ${o.batch}\n`); return 1; }
  } else {
    let src = o.src;
    let probeBody = null;
    if (o.probe) {
      probeBody = readFileSync(o.probe, 'utf8');
      if (!src) {
        const sibling = o.probe.replace(/\.js$/, '.html');
        if (sibling !== o.probe && existsSync(sibling)) src = sibling;
      }
    }
    jobs.push({ src, png: o.png, layout: o.layout, probe: probeBody, out: o.out });
  }

  let chrome;
  try {
    chrome = await launchChrome({ width: o.width, height: o.height, dpr: o.dpr, userAgent: o.userAgent });
  } catch (e) {
    process.stderr.write(`chrome_ref: ${e.message}\n`);
    return 1;
  }
  let code = 0;
  try {
    for (const j of jobs) {
      try {
        const timedOut = await renderPage(chrome, o, j.src, j.png, j.layout, j.probe, j.out);
        if (timedOut) code = Math.max(code, 3);
        if (o.batch && o.logLevel === 'info') process.stdout.write(`wrote ${relative(process.cwd(), j.layout)}\n`);
      } catch (e) {
        process.stderr.write(`chrome_ref: ${j.src || 'probe'}: ${e.message}\n`);
        code = 1;
      }
    }
  } finally {
    await chrome.close();
  }
  return code;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main().then((c) => process.exit(c), (e) => { process.stderr.write(`chrome_ref: ${e.stack || e}\n`); process.exit(1); });
}
