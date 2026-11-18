#!/usr/bin/env node
// test_web.mjs: html_web in headless Chrome (docs/design/browser.md section 8). Node >= 22, no npm dependencies.
//
//   node tools/web/test_web.mjs --build build-web [--out DIR] [--per-area 3] [--native-pages DIR] [--offline] [--keep]
//                               [--threads 0]
//   node tools/web/test_web.mjs --dist DIR [--https] [--access-key KEY] [--host-name NAME] [--out DIR]
//
// Builds nothing. Starts tools/web/server.mjs (the page, tests/pages under /pages/ and the socket proxy on one port; with
// --allow-private and all ports, since the test pages are on this machine), drives Chrome with --headless=new (never a
// visible window) over CDP (tools/chrome/cdp.mjs), and reads back canvas pixels and the engine's state through
// html_web's exports (cpp_html_state, cpp_html_eval, cpp_html_frames).
// --dist DIR runs DIR/server.mjs from DIR as deployed (default egress policy, no test pages): only the proxy, example and
// wikipedia checks. --https serves it with a self-signed certificate made for the run (Chrome gets
// --ignore-certificate-errors); --access-key KEY sets CPP_HTML_ACCESS_KEY and logs in through the page's prompt first.
// --host-name NAME opens the page as NAME (Chrome maps it to 127.0.0.1; the server gets --allowed-host NAME, so it needs
// --access-key): without --https that is plain HTTP under a name that is not localhost, as on a public server without
// TLS, where the page is not cross-origin isolated and must run the single-threaded build (html_web_st) through the
// relay. --threads 0 asks the page for the single-threaded build on localhost too (?threads=0).
//
// Required checks (exit 1 when one fails):
//   proxy      a wrong token, a wrong Origin, a wrong Host, no token, no access key (when set) and a non-loopback address
//              are refused; the right ones get 101 (the threaded build's bridge, /, and the single-threaded build's
//              relay, /relay)
//   build      the page runs the threaded build where it is cross-origin isolated (localhost, HTTPS) and the
//              single-threaded one elsewhere (plain HTTP under --host-name) or when asked (--threads 0)
//   hello      tests/pages/basic/hello.html draws text
//   js         tests/pages/js/dom-01.html and timer-01.html run their scripts
//   example    https://example.com loads over TLS through the proxy
//   wikipedia  https://en.wikipedia.org/wiki/Scalable_Vector_Graphics loads, and wheel scrolling scrolls it
//   deep       a page nested 512 elements deep renders (deeper ones are reported)
// Reported without a pass threshold: pixel differences of a sample of reference pages (--per-area per area) from the
// native html_render PNGs (<name>.actual.png in --native-pages, default tests/pages), the worst pages with their PNGs
// and diff images in --out; sizes of html_web.{wasm,js,data}; load times; scroll frame times. --offline skips the two
// internet checks. Results: <out>/test_web.json.
//
// Run it under the machine's memory cap: _tools/memcap.sh -m 1500 node tools/web/test_web.mjs --build build-web
// Peak footprint of the run's process tree (Node, server, Chrome; measured as memcap.sh does, 2026-11-16): about 1.25 GB
// for --build and plain --dist, 1.35-1.4 GB for --dist --https, mostly html_web's wasm heap on Wikipedia. Chrome runs
// with one renderer process and no back-forward cache to keep it there; when the 1500 MB cap still trips on a machine
// under memory pressure, rerun with -m 1700 rather than dropping the Wikipedia check.

import { spawn, execFileSync } from 'node:child_process';
import { request as httpRequest } from 'node:http';
import { request as httpsRequest } from 'node:https';
import { connect as tlsConnect } from 'node:tls';
import { existsSync, mkdirSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import { networkInterfaces } from 'node:os';
import { connect, isIP } from 'node:net';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { inflateSync, deflateSync, crc32 } from 'node:zlib';
import { launchChrome } from '../chrome/cdp.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, '..', '..');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// --- options ------------------------------------------------------------------------------------------------------------
const opts = { build: null, dist: null, https: false, accessKey: null, out: null, perArea: 3, nativePages: join(ROOT, 'tests', 'pages'), offline: false, keep: false };
for (let i = 2; i < process.argv.length; ++i) {
  const a = process.argv[i];
  if (a === '--build') opts.build = resolve(process.argv[++i]);
  else if (a === '--dist') opts.dist = resolve(process.argv[++i]);
  else if (a === '--https') opts.https = true;
  else if (a === '--access-key') opts.accessKey = process.argv[++i];
  else if (a === '--out') opts.out = resolve(process.argv[++i]);
  else if (a === '--per-area') opts.perArea = Number(process.argv[++i]);
  else if (a === '--native-pages') opts.nativePages = resolve(process.argv[++i]);
  else if (a === '--offline') opts.offline = true;
  else if (a === '--host-name') opts.hostName = process.argv[++i];
  else if (a === '--threads') opts.threads = process.argv[++i];
  else if (a === '--keep') opts.keep = true;
  else { console.error(`test_web: unknown argument ${a}`); process.exit(2); }
}
if (!opts.build && !opts.dist) { console.error('usage: test_web.mjs --build <emscripten build dir> | --dist <dist dir> [--out DIR]'); process.exit(2); }
opts.out ||= opts.build ? join(opts.build, 'test_web') : join(opts.dist, '..', 'test_web_dist');
mkdirSync(opts.out, { recursive: true });

// --- PNG (8-bit grey/RGB/RGBA, not interlaced) ----------------------------------------------------------------------------
function decodePng(buf) {
  let pos = 8, width = 0, height = 0, depth = 0, type = 0, interlace = 0;
  const idat = [];
  while (pos < buf.length) {
    const len = buf.readUInt32BE(pos), tag = buf.toString('latin1', pos + 4, pos + 8), data = buf.subarray(pos + 8, pos + 8 + len);
    if (tag === 'IHDR') { width = data.readUInt32BE(0); height = data.readUInt32BE(4); depth = data[8]; type = data[9]; interlace = data[12]; }
    else if (tag === 'IDAT') idat.push(data);
    else if (tag === 'IEND') break;
    pos += 12 + len;
  }
  const channels = { 0: 1, 2: 3, 4: 2, 6: 4 }[type];
  if (depth !== 8 || interlace || !channels) throw new Error(`unsupported PNG (depth ${depth}, type ${type}, interlace ${interlace})`);
  const raw = inflateSync(Buffer.concat(idat)), stride = width * channels, out = Buffer.alloc(width * height * 4);
  let prev = Buffer.alloc(stride), cur = Buffer.alloc(stride);
  for (let y = 0; y < height; ++y) {
    const f = raw[y * (stride + 1)], line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
    for (let x = 0; x < stride; ++x) {
      const a = x >= channels ? cur[x - channels] : 0, b = prev[x], c = x >= channels ? prev[x - channels] : 0;
      let v = line[x];
      if (f === 1) v += a;
      else if (f === 2) v += b;
      else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) { const p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c); v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
      cur[x] = v & 255;
    }
    for (let x = 0; x < width; ++x) {
      const o = (y * width + x) * 4, s = x * channels;
      if (channels >= 3) { out[o] = cur[s]; out[o + 1] = cur[s + 1]; out[o + 2] = cur[s + 2]; }
      else { out[o] = out[o + 1] = out[o + 2] = cur[s]; }
      out[o + 3] = channels === 4 ? cur[s + 3] : channels === 2 ? cur[s + 1] : 255;
    }
    [prev, cur] = [cur, prev];
  }
  return { width, height, data: out };
}

function encodePng({ width, height, data }) {
  const chunk = (tag, body) => {
    const head = Buffer.alloc(8);
    head.writeUInt32BE(body.length, 0);
    head.write(tag, 4, 'latin1');
    const crc = Buffer.alloc(4);
    crc.writeUInt32BE(crc32(Buffer.concat([head.subarray(4), body])) >>> 0);
    return Buffer.concat([head, body, crc]);
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(width, 0); ihdr.writeUInt32BE(height, 4); ihdr[8] = 8; ihdr[9] = 6;
  const raw = Buffer.alloc((width * 4 + 1) * height);
  for (let y = 0; y < height; ++y) data.copy(raw, y * (width * 4 + 1) + 1, y * width * 4, (y + 1) * width * 4);
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

// Pixels whose largest channel difference exceeds `tolerance` (run_pages.py's default 24), over the common area.
function compareImages(a, b, tolerance = 24) {
  const w = Math.min(a.width, b.width), h = Math.min(a.height, b.height);
  let differing = 0, sum = 0, max = 0;
  const diff = { width: w, height: h, data: Buffer.alloc(w * h * 4) };
  for (let y = 0; y < h; ++y) for (let x = 0; x < w; ++x) {
    const i = (y * a.width + x) * 4, j = (y * b.width + x) * 4, o = (y * w + x) * 4;
    let d = 0;
    for (let c = 0; c < 3; ++c) { const e = Math.abs(a.data[i + c] - b.data[j + c]); sum += e; if (e > d) d = e; }
    if (d > max) max = d;
    const grey = (b.data[j] + b.data[j + 1] + b.data[j + 2]) / 3;
    if (d > tolerance) { ++differing; diff.data[o] = 255; diff.data[o + 1] = 0; diff.data[o + 2] = 0; }
    else { const g = 128 + grey / 2; diff.data[o] = diff.data[o + 1] = diff.data[o + 2] = g; }
    diff.data[o + 3] = 255;
  }
  return { differingFraction: differing / (w * h), meanChannelDiff: sum / (w * h * 3), maxChannelDiff: max, sizeMatch: a.width === b.width && a.height === b.height, diff };
}

// --- the server and the proxy -------------------------------------------------------------------------------------------
// A self-signed certificate for 127.0.0.1 and localhost, made with openssl for this run.
function makeCertificate() {
  const dir = join(opts.out, 'tls');
  mkdirSync(dir, { recursive: true });
  execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '2', '-subj', '/CN=localhost',
                           '-addext', 'subjectAltName=DNS:localhost,IP:127.0.0.1', '-keyout', join(dir, 'key.pem'), '-out', join(dir, 'cert.pem')],
               { stdio: 'ignore' });
  return { cert: join(dir, 'cert.pem'), key: join(dir, 'key.pem') };
}

function startServer() {
  return new Promise((res, rej) => {
    const script = opts.dist ? join(opts.dist, 'server.mjs') : join(HERE, 'server.mjs');
    const args = [script, ...(opts.dist ? [] : [opts.build]), '--port', '0', '--json', '--log', 'info'];
    if (!opts.dist) args.push('--pages', join(ROOT, 'tests', 'pages'), '--allow-private', '--allow-ports', 'all');
    if (opts.https) { const c = makeCertificate(); args.push('--cert', c.cert, '--key', c.key); }
    if (opts.hostName) args.push('--allowed-host', opts.hostName);
    const env = { ...process.env };
    delete env.CPP_HTML_ACCESS_KEY;
    if (opts.accessKey) env.CPP_HTML_ACCESS_KEY = opts.accessKey;
    const child = spawn(process.execPath, args, { cwd: opts.dist || ROOT, env, stdio: ['ignore', 'pipe', 'pipe'] });
    const log = [];
    child.stderr.on('data', (d) => { for (const l of d.toString().split('\n')) if (l && log.length < 400) log.push(l); });
    let text = '';
    const timer = setTimeout(() => rej(new Error('server.mjs did not start within 30 s')), 30000);
    child.on('exit', (code) => { clearTimeout(timer); rej(new Error(`server.mjs exited (${code}): ${log.slice(-5).join(' / ')}`)); });
    child.stdout.on('data', (d) => {
      text += d.toString();
      const line = text.split('\n').find((l) => l.startsWith('{'));
      if (line) { clearTimeout(timer); res({ child, log, info: JSON.parse(line) }); }
    });
  });
}

// An HTTP(S) request to the server without a browser: {status, headers, body}.
function request(path, { method = 'GET', headers = {}, body = null } = {}) {
  const u = new URL(path, serverInfo.url);
  return new Promise((res, rej) => {
    const req = (u.protocol === 'https:' ? httpsRequest : httpRequest)(u, { method, headers, rejectUnauthorized: false }, (r) => {
      const parts = [];
      r.on('data', (d) => parts.push(d));
      r.on('end', () => res({ status: r.statusCode, headers: r.headers, body: Buffer.concat(parts).toString() }));
    });
    req.on('error', rej);
    req.setTimeout(10000, () => req.destroy(new Error('timeout')));
    req.end(body);
  });
}

// The page address with this session's token: the server redirects / there (after the access key, when set).
async function pageAddress() {
  const headers = {};
  if (opts.accessKey) {
    const login = await request('/__login', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
                                              body: `key=${encodeURIComponent(opts.accessKey)}&next=/` });
    if (login.status !== 303) throw new Error(`login answered ${login.status}`);
    headers.Cookie = String(login.headers['set-cookie']).split(';')[0];
  }
  const r = await request('/', { headers });
  if (r.status !== 302) throw new Error(`/ answered ${r.status}`);
  const page = new URL(r.headers.location, serverInfo.url);
  return { url: page.href, token: page.searchParams.get('token'), cookie: headers.Cookie || null };
}

// One raw WebSocket upgrade request; resolves with the status line, or the connection error's code.
function upgrade(host, port, path, origin, { hostHeader = `${host}:${port}`, cookie = null, tls = false } = {}) {
  return new Promise((res) => {
    const sock = tls ? tlsConnect({ host, port, rejectUnauthorized: false, servername: isIP(host) ? undefined : host }) : connect({ host, port });
    let data = '';
    const done = (v) => { sock.destroy(); res(v); };
    sock.setTimeout(5000, () => done('timeout'));
    sock.on('error', (e) => done(e.code || String(e)));
    sock.on(tls ? 'secureConnect' : 'connect', () => {
      sock.write(`GET ${path} HTTP/1.1\r\nHost: ${hostHeader}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n` +
                 `Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n` + (origin ? `Origin: ${origin}\r\n` : '') +
                 (cookie ? `Cookie: ${cookie}\r\n` : '') + '\r\n');
    });
    sock.on('data', (d) => { data += d.toString('latin1'); if (data.includes('\r\n')) done(data.split('\r\n')[0]); });
    sock.on('end', () => done(data.split('\r\n')[0] || 'closed'));
  });
}

async function proxyChecks(info, access) {
  const tls = opts.https, origin = new URL(info.url).origin, port = info.port, good = `/?token=${access.token}`, cookie = access.cookie;
  const relay = `/relay?token=${access.token}`;
  const r = {
    rightTokenAndOrigin: await upgrade('127.0.0.1', port, good, origin, { cookie, tls }),
    wrongToken: await upgrade('127.0.0.1', port, `/?token=${'x'.repeat(access.token.length)}`, origin, { cookie, tls }),
    noToken: await upgrade('127.0.0.1', port, '/', origin, { cookie, tls }),
    wrongOrigin: await upgrade('127.0.0.1', port, good, 'http://evil.example', { cookie, tls }),
    noOrigin: await upgrade('127.0.0.1', port, good, null, { cookie, tls }),
    wrongHost: await upgrade('127.0.0.1', port, good, `${tls ? 'https' : 'http'}://rebound.example:${port}`, { hostHeader: `rebound.example:${port}`, cookie, tls }),
    relayRight: await upgrade('127.0.0.1', port, relay, origin, { cookie, tls }),
    relayWrongToken: await upgrade('127.0.0.1', port, `/relay?token=${'x'.repeat(access.token.length)}`, origin, { cookie, tls }),
    relayNoToken: await upgrade('127.0.0.1', port, '/relay', origin, { cookie, tls }),
    relayWrongOrigin: await upgrade('127.0.0.1', port, relay, 'http://evil.example', { cookie, tls }),
    relayWrongHost: await upgrade('127.0.0.1', port, relay, `${tls ? 'https' : 'http'}://rebound.example:${port}`, { hostHeader: `rebound.example:${port}`, cookie, tls }),
  };
  if (opts.hostName) {
    // As the browser reaches it: Host and Origin are the name.
    const named = `${tls ? 'https' : 'http'}://${opts.hostName}:${port}`;
    r.relayByName = await upgrade('127.0.0.1', port, relay, named, { hostHeader: `${opts.hostName}:${port}`, cookie, tls });
    r.relayByNameOtherOrigin = await upgrade('127.0.0.1', port, relay, origin, { hostHeader: `${opts.hostName}:${port}`, cookie, tls });
  }
  if (opts.accessKey) {
    r.noAccessKey = await upgrade('127.0.0.1', port, good, origin, { tls });
    r.relayNoAccessKey = await upgrade('127.0.0.1', port, relay, origin, { tls });
  }
  const lan = Object.values(networkInterfaces()).flat().find((a) => a && !a.internal && a.family === 'IPv4');
  r.nonLoopbackAddress = lan ? lan.address : null;
  r.nonLoopback = lan ? await upgrade(lan.address, port, good, origin, { tls }) : 'no non-loopback IPv4 address on this machine';
  try {
    r.listening = execFileSync('lsof', ['-nP', `-iTCP:${port}`, '-sTCP:LISTEN'], { encoding: 'utf8' }).trim().split('\n').slice(1)
      .map((l) => l.split(/\s+/).slice(-2).join(' '));
  } catch { r.listening = []; }
  const refused = (s) => /^HTTP\/1\.1 (403|404)/.test(s);
  r.pass = r.rightTokenAndOrigin.startsWith('HTTP/1.1 101') && refused(r.wrongToken) && refused(r.noToken) && refused(r.wrongOrigin) &&
           refused(r.noOrigin) && refused(r.wrongHost) && (!opts.accessKey || r.noAccessKey.startsWith('HTTP/1.1 401')) &&
           r.relayRight.startsWith('HTTP/1.1 101') && refused(r.relayWrongToken) && refused(r.relayNoToken) && refused(r.relayWrongOrigin) &&
           refused(r.relayWrongHost) && (!opts.accessKey || r.relayNoAccessKey.startsWith('HTTP/1.1 401')) &&
           (!opts.hostName || (r.relayByName.startsWith('HTTP/1.1 101') && refused(r.relayByNameOtherOrigin))) &&
           (!lan || /ECONNREFUSED|EHOSTUNREACH|ENETUNREACH|timeout/.test(r.nonLoopback)) && r.listening.every((l) => l.includes('127.0.0.1:'));
  return r;
}

// --- html_web in Chrome -------------------------------------------------------------------------------------------------
async function evaluate(page, expression, timeoutMs = 60000) {
  const r = await page.send('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }, timeoutMs);
  if (r.exceptionDetails) throw new Error(`${expression.slice(0, 80)}: ${r.exceptionDetails.exception?.description || r.exceptionDetails.text}`);
  return r.result.value;
}
const state = async (page) => JSON.parse((await evaluate(page, "(() => { try { return window.Module && Module._cpp_html_state ? Module.ccall('cpp_html_state', 'string') : '{}'; } catch { return '{}'; } })()")) || '{}');

async function openHtmlWeb(page, info, query) {
  const url = `${info.pageUrl}&${query}`;
  await page.send('Page.navigate', { url });
  const t0 = Date.now();
  for (;;) {
    const s = await state(page).catch(() => ({}));
    if (s.url !== undefined) return { startupMs: Date.now() - t0, state: s };
    if (Date.now() - t0 > 60000) throw new Error('html_web did not start within 60 s');
    await sleep(50);
  }
}

// Until the page loaded, the network is idle and no frame is pending for a while (the settle rule's spirit in real time).
async function settle(page, timeoutMs = 45000, quietMs = 400) {
  const t0 = Date.now();
  let quietSince = 0, s = {};
  for (;;) {
    s = await state(page);
    const quiet = s.loadComplete && s.networkIdle && !s.frameRequested && s.network.pending === 0 && s.network.active === 0;
    if (quiet) { quietSince ||= Date.now(); if (Date.now() - quietSince >= quietMs) return { ms: Date.now() - t0, state: s, settled: true }; }
    else quietSince = 0;
    if (Date.now() - t0 > timeoutMs) return { ms: Date.now() - t0, state: s, settled: false };
    await sleep(50);
  }
}

async function canvasImage(page) {
  const url = await evaluate(page, "(Module._cpp_canvas_flush_all && Module._cpp_canvas_flush_all(), document.getElementById('canvas').toDataURL('image/png'))");
  return decodePng(Buffer.from(url.slice(url.indexOf(',') + 1), 'base64'));
}

async function navigateAndTime(page, address, timeoutMs = 90000) {
  await evaluate(page, 'Module.ccall("cpp_html_frames", "string")');
  const t0 = Date.now();
  await evaluate(page, `Module.ccall('cpp_html_navigate', null, ['string'], [${JSON.stringify(address)}])`);
  let loadMs = null;
  for (;;) {
    const s = await state(page);
    if (loadMs === null && s.loadComplete && s.url && s.url !== 'about:blank') loadMs = Date.now() - t0;
    if (loadMs !== null) break;
    if (Date.now() - t0 > timeoutMs) break;
    await sleep(25);
  }
  const settled = await settle(page, timeoutMs);
  return { loadMs, settledMs: Date.now() - t0, state: settled.state, settled: settled.settled };
}

const quantile = (xs, q) => { if (!xs.length) return null; const s = [...xs].sort((a, b) => a - b); return s[Math.min(s.length - 1, Math.floor(q * (s.length - 1) + 0.5))]; };
const round = (x, d = 2) => (x === null || x === undefined ? x : Math.round(x * 10 ** d) / 10 ** d);

// The reference pages: per area, `perArea` pages spread over the sorted list of those with a native PNG.
function samplePages() {
  const out = [];
  for (const area of readdirSync(opts.nativePages).sort()) {
    const dir = join(opts.nativePages, area);
    if (!statSync(dir).isDirectory()) continue;
    const pages = readdirSync(dir).filter((f) => f.endsWith('.actual.png')).map((f) => f.slice(0, -'.actual.png'.length))
      .filter((n) => existsSync(join(ROOT, 'tests', 'pages', area, n + '.html'))).sort();
    const n = Math.min(opts.perArea, pages.length);
    for (let k = 0; k < n; ++k) out.push({ area, name: pages[Math.floor((k + 0.5) * pages.length / n)] });
  }
  return out;
}

// --- main ---------------------------------------------------------------------------------------------------------------
const results = { checks: {}, sizes: {}, timings: {}, reference: {}, processes: {} };
const appDir = opts.dist || join(opts.build, 'apps', 'html_web');
for (const ext of ['wasm', 'js', 'data', 'html']) {
  const f = join(appDir, opts.dist && ext === 'html' ? 'index.html' : `html_web.${ext}`);
  results.sizes[ext] = existsSync(f) ? statSync(f).size : null;
}
for (const ext of ['wasm', 'js']) {
  const f = join(appDir, `html_web_st.${ext}`);
  results.sizes[`st_${ext}`] = existsSync(f) ? statSync(f).size : null;
}
// The build the page must choose: threaded where it is cross-origin isolated (localhost, or HTTPS under any name).
const expectedBuild = (opts.hostName && !opts.https) || opts.threads === '0' ? 'single-threaded' : 'threaded';

let server = null, chrome = null, failed = false, serverInfo = null;
const consoleLines = [];
let exceptions = 0;
const pass = (name, ok, detail) => { results.checks[name] = { pass: !!ok, ...detail }; if (!ok) failed = true; console.log(`${ok ? 'PASS' : 'FAIL'} ${name}`); };
try {
  server = await startServer();
  const info = serverInfo = server.info;
  results.processes.server = info.pid;
  results.mode = { dist: !!opts.dist, https: opts.https, accessKey: !!opts.accessKey, hostName: opts.hostName || null, expectedBuild };
  const access = await pageAddress();
  info.pageUrl = access.url + (opts.threads === '0' ? '&threads=0' : '');
  // --host-name NAME: Chrome reaches the server as NAME (mapped to 127.0.0.1), as a deployed page under its own name.
  const asNamed = (u) => { if (!opts.hostName) return u; const x = new URL(u); x.hostname = opts.hostName; return x.href; };
  info.pageUrl = asNamed(info.pageUrl);
  const chromeUrl = asNamed(info.url);

  const proxy = await proxyChecks(info, access);
  pass('proxy', proxy.pass, proxy);

  chrome = await launchChrome({ width: 1280, height: 860, dpr: 1,
                                extraArgs: ['--enable-features=SharedArrayBuffer', ...(opts.https ? ['--ignore-certificate-errors'] : []),
                                            // fewer processes and no cached pages: the run's peak stays clear of the 1500 MB cap
                                            '--renderer-process-limit=1', '--disable-site-isolation-trials',
                                            '--disable-features=Translate,MediaRouter,BackForwardCache', '--js-flags=--max-old-space-size=256',
                                            ...(opts.hostName ? [`--host-resolver-rules=MAP ${opts.hostName} 127.0.0.1`] : [])] });
  results.chrome = chrome.version;
  try {
    const p = await chrome.browser.send('SystemInfo.getProcessInfo');
    results.processes.chrome = p.processInfo.map((x) => x.id);
  } catch { results.processes.chrome = []; }
  const page = await chrome.newPage();
  await page.send('Page.enable');
  await page.send('Runtime.enable');
  page.on('Runtime.consoleAPICalled', (e) => { if (consoleLines.length < 400) consoleLines.push(`${e.type}: ${e.args.map((a) => a.value ?? a.description).join(' ')}`); });
  page.on('Runtime.exceptionThrown', (e) => ++exceptions && consoleLines.push(`exception: ${e.exceptionDetails.exception?.description || e.exceptionDetails.text}`));

  if (opts.accessKey) {
    // The page's prompt: the server answers / with its login form until the key was given once.
    await page.send('Page.navigate', { url: chromeUrl });
    await sleep(500);
    const asked = await evaluate(page, "!!document.querySelector('input[name=key]')");
    await evaluate(page, `(() => { document.querySelector('input[name=key]').value = ${JSON.stringify(opts.accessKey)}; document.querySelector('form').submit(); })()`);
    await sleep(800);
    const s = await openHtmlWeb(page, info, 'viewport=1280x720');
    pass('accessKey', asked && s.state.url !== undefined, { promptShown: asked });
  }
  {
    // Which build runs, and that it is the one this page should get.
    const started = await openHtmlWeb(page, info, 'viewport=1280x720');
    const isolated = await evaluate(page, 'window.crossOriginIsolated === true');
    const script = await evaluate(page, "[...document.scripts].map((s) => s.src).filter(Boolean).map((s) => s.split('/').pop()).join(',')");
    const label = await evaluate(page, "(document.getElementById('build') || {}).textContent || ''");
    pass('build', started.state.build === expectedBuild && isolated === !(opts.hostName && !opts.https) &&
         script === (expectedBuild === 'threaded' ? 'html_web.js' : 'html_web_st.js'),
         { build: started.state.build, expected: expectedBuild, crossOriginIsolated: isolated, script, label, pageOrigin: await evaluate(page, 'location.origin') });
    results.timings.startupMs = started.startupMs;
  }
  if (opts.dist) {
    // (startup measured above)
  } else {
  // Startup, then the reference pages in reference mode (html_render's settings: hidden scrollbars, seeded random).
  const pagesURL = `http://127.0.0.1:${info.port}/pages`;
  await openHtmlWeb(page, info, `viewport=1280x720&chrome=0&reference=1&url=${encodeURIComponent(pagesURL + '/basic/hello.html')}`);
  const helloSettle = await settle(page);
  const hello = await canvasImage(page);
  let dark = 0;
  for (let i = 0; i < hello.data.length; i += 4) if (hello.data[i] + hello.data[i + 1] + hello.data[i + 2] < 300) ++dark;
  const helloNative = existsSync(join(opts.nativePages, 'basic', 'hello.actual.png')) ? compareImages(hello, decodePng(readFileSync(join(opts.nativePages, 'basic', 'hello.actual.png')))) : null;
  writeFileSync(join(opts.out, 'hello.web.png'), encodePng(hello));
  pass('hello', helloSettle.state.title === 'Hello' && dark > 300, { title: helloSettle.state.title, darkPixels: dark, size: `${hello.width}x${hello.height}`,
       differingFraction: helloNative && round(helloNative.differingFraction, 5) });

  const reference = [];
  for (const { area, name } of samplePages()) {
    const address = `${pagesURL}/${area}/${name}.html`;
    const nav = await navigateAndTime(page, address, 45000).catch((e) => ({ error: String(e) }));
    const entry = { page: `${area}/${name}`, loadMs: nav.loadMs, settled: nav.settled };
    try {
      const web = await canvasImage(page);
      const native = decodePng(readFileSync(join(opts.nativePages, area, `${name}.actual.png`)));
      const c = compareImages(web, native);
      Object.assign(entry, { differingFraction: c.differingFraction, meanChannelDiff: c.meanChannelDiff, maxChannelDiff: c.maxChannelDiff, sizeMatch: c.sizeMatch });
      entry._web = web; entry._diff = c.diff;
    } catch (e) { entry.error = String(e); }
    reference.push(entry);
    console.log(`  ${entry.page}: ${entry.error ? entry.error : `${round(100 * entry.differingFraction, 3)}% differing, mean ${round(entry.meanChannelDiff, 3)}`}`);
  }
  const ok = reference.filter((r) => r.differingFraction !== undefined);
  const fr = ok.map((r) => r.differingFraction);
  const worst = [...ok].sort((a, b) => b.differingFraction - a.differingFraction).slice(0, 8);
  for (const w of worst) {
    const base = w.page.replace('/', '__');
    writeFileSync(join(opts.out, `${base}.web.png`), encodePng(w._web));
    writeFileSync(join(opts.out, `${base}.diff.png`), encodePng(w._diff));
  }
  const strip = (r) => Object.fromEntries(Object.entries(r).filter(([k]) => !k.startsWith('_')).map(([k, v]) => [k, typeof v === 'number' ? round(v, 5) : v]));
  results.reference = {
    pages: reference.length, compared: ok.length, areas: [...new Set(reference.map((r) => r.page.split('/')[0]))].length,
    differingFraction: { mean: round(fr.reduce((a, b) => a + b, 0) / (fr.length || 1), 5), median: round(quantile(fr, 0.5), 5), p90: round(quantile(fr, 0.9), 5), max: round(Math.max(...fr), 5) },
    identical: ok.filter((r) => r.differingFraction === 0).length, under1Percent: ok.filter((r) => r.differingFraction < 0.01).length,
    worst: worst.map(strip), all: reference.map(strip),
  };

  // JavaScript runs.
  const dom = await navigateAndTime(page, `${pagesURL}/js/dom-01.html`, 30000);
  const domText = await evaluate(page, `Module.ccall('cpp_html_eval', 'string', ['string'], ['document.body.lastElementChild.textContent'])`);
  const timer = await navigateAndTime(page, `${pagesURL}/js/timer-01.html`, 30000);
  const timerText = await evaluate(page, `Module.ccall('cpp_html_eval', 'string', ['string'], ['document.getElementById("d").textContent'])`);
  pass('js', domText === 'appended' && timerText === 'timeout 0', { dom01: domText, timer01: timerText, settled: dom.settled && timer.settled });

  // Deep nesting (the engine's native thread has a 64 MB stack; here the browser's main thread runs it).
  const deep = {};
  for (const depth of [64, 128, 256, 384, 512, 1000, 2000, 4000]) {
    const markup = `<!doctype html><body><script>let e=document.body;for(let i=0;i<${depth};i++){const d=document.createElement('div');d.style.paddingLeft='1px';e.appendChild(d);e=d}e.textContent='deep ${depth}'</script>`;
    const before = exceptions;
    await evaluate(page, `Module.ccall('cpp_html_load_html', null, ['string'], [${JSON.stringify(markup)}])`);
    const s = await settle(page, 30000).catch((e) => ({ error: String(e) }));
    const alive = await evaluate(page, "!(window.Module && Module.ABORT)").catch(() => false);
    const innermost = 'const d = document.getElementsByTagName("div"); d.length + ":" + (d.length ? d[d.length - 1].textContent : "")';
    const text = alive ? await evaluate(page, `Module.ccall('cpp_html_eval', 'string', ['string'], [${JSON.stringify(innermost)}])`).catch(() => null) : null;
    // A rendering update that overflows the browser's stack throws out of the frame callback (RangeError).
    const threw = exceptions > before;
    deep[depth] = { rendered: !!(alive && s.settled && text === `${depth}:deep ${depth}` && !threw), alive, threw };
    if (!alive) {
      await openHtmlWeb(page, info, 'viewport=1280x720&chrome=0');  // start again after a crash
      break;
    }
  }
  pass('deep', deep[512]?.rendered, deep);
  }

  if (!opts.offline) {
    // The internet, in the normal mode (scrollbars painted), from a started html_web.
    await openHtmlWeb(page, info, 'viewport=1280x720');
    const bridge = (await settle(page, 15000)).state.bridge;
    // The bridge's WebSocket goes to the page's own origin (main.cpp): with --host-name, wss://NAME:port.
    const pageOrigin = await evaluate(page, 'location.origin');
    const ex = await navigateAndTime(page, 'https://example.com/', 60000);
    const exTitle = ex.state.title;
    pass('example', exTitle === 'Example Domain' && !ex.state.loadFailed && ex.state.url.startsWith('https://example.com'),
         { title: exTitle, url: ex.state.url, loadMs: ex.loadMs, settledMs: ex.settledMs, bridge, pageOrigin, network: ex.state.network });
    results.timings.exampleLoadMs = ex.loadMs;
    writeFileSync(join(opts.out, 'example.web.png'), encodePng(await canvasImage(page)));

    const wiki = await navigateAndTime(page, 'https://en.wikipedia.org/wiki/Scalable_Vector_Graphics', 120000);
    results.timings.wikipediaLoadMs = wiki.loadMs;
    results.timings.wikipediaSettledMs = wiki.settledMs;
    const before = await canvasImage(page);
    writeFileSync(join(opts.out, 'wikipedia.web.png'), encodePng(before));
    await evaluate(page, 'Module.ccall("cpp_html_frames", "string")');
    const scrollStart = Date.now();
    for (let i = 0; i < 40; ++i) {
      await page.send('Input.dispatchMouseEvent', { type: 'mouseWheel', x: 640, y: 400, deltaX: 0, deltaY: 100 });
      await sleep(16);
    }
    await sleep(600);
    const frames = JSON.parse(await evaluate(page, 'Module.ccall("cpp_html_frames", "string")')).filter((f) => f.at >= 0);
    const after = await state(page);
    const afterImage = await canvasImage(page);
    writeFileSync(join(opts.out, 'wikipedia-scrolled.web.png'), encodePng(afterImage));
    const changed = compareImages(before, afterImage).differingFraction;
    const totals = frames.map((f) => f.total);
    results.timings.scroll = {
      wheelEvents: 40, deltaY: 100, wallMs: Date.now() - scrollStart, frames: frames.length, scrollBlits: frames.filter((f) => f.scrollBlit).length,
      frameMs: { median: round(quantile(totals, 0.5)), p95: round(quantile(totals, 0.95)), max: round(Math.max(...totals)) },
      rasterMs: { median: round(quantile(frames.map((f) => f.raster), 0.5)), p95: round(quantile(frames.map((f) => f.raster), 0.95)) },
      blitMs: { median: round(quantile(frames.filter((f) => f.scrollBlit).map((f) => f.blit), 0.5)) },
    };
    pass('wikipedia', /Scalable Vector Graphics|^SVG\b/.test(wiki.state.title) &&  // the article moved to "SVG" (a redirect)
         !wiki.state.loadFailed && after.scrollY > 0 && changed > 0.05,
         { title: wiki.state.title, loadMs: wiki.loadMs, settledMs: wiki.settledMs, settled: wiki.settled, scrollY: after.scrollY,
           pixelsChangedByScroll: round(changed, 4), network: after.network });
  }
} catch (e) {
  failed = true;
  results.error = String(e && e.stack || e);
  console.error(results.error);
} finally {
  results.console = consoleLines.slice(-60);
  if (server) results.serverLog = server.log.slice(-60);
  if (failed) for (const l of consoleLines.slice(-30)) console.error(`  console ${l}`);
  if (chrome) await chrome.close().catch(() => {});
  if (server) {
    server.child.kill('SIGTERM');
    await new Promise((r) => { if (server.child.exitCode !== null) r(); else { server.child.once('exit', r); setTimeout(r, 8000); } });
  }
  const alive = (pid) => { try { process.kill(pid, 0); return true; } catch { return false; } };
  await sleep(500);
  const pids = [results.processes.server, ...(results.processes.chrome || [])].filter(Boolean);
  for (const pid of pids) if (alive(pid)) { try { process.kill(pid, 'SIGKILL'); } catch {} }
  results.processes.leftAlive = pids.filter(alive);
  writeFileSync(join(opts.out, 'test_web.json'), JSON.stringify(results, null, 2));
  console.log(JSON.stringify({ checks: Object.fromEntries(Object.entries(results.checks).map(([k, v]) => [k, v.pass])), sizes: results.sizes,
                               timings: results.timings, reference: { ...results.reference, all: undefined } }, null, 2));
  console.log(`test_web: ${failed ? 'FAILED' : 'passed'}; details in ${join(opts.out, 'test_web.json')}`);
  process.exit(failed ? 1 : 0);
}
