#!/usr/bin/env node
// bench_web.mjs: load times of html_web in headless Chrome (the web build's counterpart of tools/bench_load.py).
//
//   node tools/web/bench_web.mjs --build build-web [--runs 3] [--json out.json] [--host-name NAME] URL...
//
// Starts tools/web/server.mjs (the page, tests/pages and the socket proxy on one port; --allow-private and all ports, as
// test_web.mjs does), takes the page address with the session token from its / redirect, opens html_web once with
// --headless=new (never a visible window), then navigates to each URL --runs times (a fresh navigation each time, the HTTP cache as the engine
// keeps it) and reports per URL the medians of: load (the load event), settled (load event, network idle and no frame
// pending for 400 ms), transfers, socket round trips (recv calls through the proxy) and the bytes received. Live sites:
// run it when the network is quiet, and compare medians. --host-name NAME opens the page as http://NAME:<port>/ (Chrome
// maps NAME to 127.0.0.1): plain HTTP under a name that is not localhost, so the page is not cross-origin isolated and
// runs the single-threaded build (html_web_st), as on a public server without HTTPS; --threads 0 asks for that build on
// localhost (?threads=0). Run it under the machine's memory cap:
//   _tools/memcap.sh -m 1500 node tools/web/bench_web.mjs --build build-web https://github.com/

import { spawn } from 'node:child_process';
import { get as httpGet } from 'node:http';
import { writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { launchChrome } from '../chrome/cdp.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, '..', '..');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const opts = { build: null, runs: 3, json: null, hostName: null, urls: [] };
for (let i = 2; i < process.argv.length; ++i) {
  const a = process.argv[i];
  if (a === '--build') opts.build = resolve(process.argv[++i]);
  else if (a === '--runs') opts.runs = Number(process.argv[++i]);
  else if (a === '--json') opts.json = resolve(process.argv[++i]);
  else if (a === '--host-name') opts.hostName = process.argv[++i];
  else if (a === '--threads') opts.threads = process.argv[++i];
  else if (a === '--console') opts.console = true;
  else if (a.startsWith('--')) { console.error(`bench_web: unknown option ${a}`); process.exit(2); }
  else opts.urls.push(a);
}
if (!opts.build || !opts.urls.length) {
  console.error('usage: bench_web.mjs --build <emscripten build dir> [--runs N] [--json out.json] URL...');
  process.exit(2);
}

function startServer() {
  return new Promise((res, rej) => {
    const child = spawn(process.execPath, [join(HERE, 'server.mjs'), opts.build, '--port', '0', '--pages', join(ROOT, 'tests', 'pages'),
                                           '--json', '--allow-private', '--allow-ports', 'all',
                                           ...(opts.hostName ? ['--allowed-host', opts.hostName, '--public'] : [])],
                        { cwd: ROOT, stdio: ['ignore', 'pipe', 'inherit'] });
    let text = '';
    const timer = setTimeout(() => rej(new Error('server.mjs did not start within 60 s')), 60000);
    child.on('exit', (code) => { clearTimeout(timer); rej(new Error(`server.mjs exited (${code})`)); });
    child.stdout.on('data', (d) => {
      text += d.toString();
      const line = text.split('\n').find((l) => l.startsWith('{'));
      if (line) { clearTimeout(timer); res({ child, info: JSON.parse(line) }); }
    });
  });
}

// The page address with this session's token: server.mjs redirects / there (its --json url is the bare origin).
function pageAddress(origin) {
  return new Promise((res, rej) => {
    const req = httpGet(new URL('/', origin), (r) => {
      r.resume();
      if (r.statusCode !== 302 || !r.headers.location) rej(new Error(`server.mjs answered / with ${r.statusCode}`));
      else res(new URL(r.headers.location, origin).href);
    });
    req.on('error', rej);
    req.setTimeout(10000, () => req.destroy(new Error('server.mjs did not answer /')));
  });
}

async function evaluate(page, expression, timeoutMs = 60000) {
  const r = await page.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }, timeoutMs);
  if (r.exceptionDetails) throw new Error(`${expression.slice(0, 80)}: ${r.exceptionDetails.exception?.description || r.exceptionDetails.text}`);
  return r.result.value;
}
const state = async (page) => JSON.parse((await evaluate(page, "(() => { try { return window.Module && Module._cpp_html_state ? Module.ccall('cpp_html_state', 'string') : '{}'; } catch { return '{}'; } })()")) || '{}');

async function navigateAndTime(page, address, timeoutMs = 120000) {
  const before = (await state(page)).network || {};
  // The page's long tasks (over 50 ms on its main thread: script, layout, painting and, in html_web_st, the network).
  await evaluate(page, `(() => { if (!window.__longTasks) { window.__longTasks = []; new PerformanceObserver((l) => {
    for (const e of l.getEntries()) window.__longTasks.push(e.duration); }).observe({ type: 'longtask' }); } window.__longTasks.length = 0; })()`);
  const t0 = Date.now();
  await evaluate(page, `Module.ccall('cpp_html_navigate', null, ['string'], [${JSON.stringify(address)}])`);
  let loadMs = null, s = {}, quietSince = 0;
  for (;;) {
    s = await state(page);
    if (loadMs === null && s.loadComplete && s.url && s.url !== 'about:blank') loadMs = Date.now() - t0;
    const quiet = loadMs !== null && s.networkIdle && !s.frameRequested && s.network.pending === 0 && s.network.active === 0;
    if (quiet) { quietSince ||= Date.now(); if (Date.now() - quietSince >= 400) break; } else quietSince = 0;
    if (Date.now() - t0 > timeoutMs || (loadMs !== null && Date.now() - t0 - loadMs > 30000)) break;  // pages that animate
    await sleep(25);
  }
  const n = s.network || {};
  const longTasks = await evaluate(page, 'window.__longTasks.slice()');
  return { longTasks: longTasks.length, longestTaskMs: longTasks.length ? Math.round(Math.max(...longTasks)) : 0, loadMs, settledMs: quietSince ? quietSince - t0 : null, transfers: (n.transfers ?? 0) - (before.transfers ?? 0),
           roundTrips: (n.recvRoundTrips ?? 0) - (before.recvRoundTrips ?? 0), bytes: (n.bytes ?? 0) - (before.bytes ?? 0),
           title: s.title };
}

const median = (xs) => { const v = xs.filter((x) => x !== null && x !== undefined).sort((a, b) => a - b); return v.length ? v[Math.floor(v.length / 2)] : null; };

let server = null, chrome = null, page = null;
const consoleLines = [];
const results = {};
try {
  server = await startServer();
  chrome = await launchChrome({ width: 1280, height: 860, dpr: 1, extraArgs: ['--enable-features=SharedArrayBuffer',
    // as test_web.mjs: fewer processes and no cached pages keep the run under the memory cap
    '--renderer-process-limit=1', '--disable-site-isolation-trials', '--disable-features=Translate,MediaRouter,BackForwardCache',
    '--js-flags=--max-old-space-size=256', ...(opts.hostName ? [`--host-resolver-rules=MAP ${opts.hostName} 127.0.0.1`] : [])] });
  page = await chrome.newPage();
  await page.send('Page.enable');
  await page.send('Runtime.enable');
  page.on('Runtime.consoleAPICalled', (e) => consoleLines.push(`${e.type}: ${e.args.map((a) => a.value ?? a.description).join(' ')}`));
  page.on('Runtime.exceptionThrown', (e) => consoleLines.push(`exception: ${e.exceptionDetails.exception?.description || e.exceptionDetails.text}`));
  let address = await pageAddress(server.info.url);
  if (opts.hostName) { const u = new URL(address); u.hostname = opts.hostName; address = u.href; }
  await page.send('Page.navigate', { url: `${address}&viewport=1280x720&chrome=0${opts.threads === '0' ? '&threads=0' : ''}` });
  for (const t0 = Date.now(); (await state(page).catch(() => ({}))).bridge !== 'open';) {
    if (Date.now() - t0 > 60000) throw new Error(`html_web did not start within 60 s: ${JSON.stringify(await state(page).catch((e) => String(e)))}`);
    await sleep(50);
  }
  for (const url of opts.urls) {
    const runs = [];
    for (let i = 0; i < opts.runs; ++i) runs.push(await navigateAndTime(page, url));
    const m = (k) => median(runs.map((r) => r[k]));
    results[url] = { build: (await state(page)).build ?? null, longTasks: m('longTasks'), longestTaskMs: m('longestTaskMs'), loadMs: m('loadMs'), settledMs: m('settledMs'), transfers: m('transfers'), roundTrips: m('roundTrips'),
                     bytes: m('bytes'), runs };
    console.log(`${url}  load ${m('loadMs')} ms  settled ${m('settledMs')} ms  transfers ${m('transfers')}  round trips ${m('roundTrips')}  ` +
                `bytes ${m('bytes')}  long tasks ${m('longTasks')} (longest ${m('longestTaskMs')} ms)  (${runs.map((r) => r.loadMs).join(', ')})`);
  }
} catch (e) {
  console.error(`bench_web: ${e && e.stack || e}`);
  for (const l of consoleLines.slice(-20)) console.error(`  console ${l}`);
  process.exitCode = 1;
} finally {
  if (opts.console) {
    for (const l of consoleLines) console.error(`  console ${l}`);
    if (chrome && page) console.error(`  state ${JSON.stringify(await state(page).catch((e) => String(e)))}`);
  }
  if (chrome) await chrome.close().catch(() => {});
  if (server) {
    server.child.kill('SIGTERM');
    await new Promise((r) => { if (server.child.exitCode !== null) r(); else { server.child.once('exit', r); setTimeout(r, 8000); } });
  }
  if (opts.json) writeFileSync(opts.json, JSON.stringify(results, null, 2));
}
