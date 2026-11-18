#!/usr/bin/env node
// server.mjs: serves html_web (the browser in WebAssembly) and is its socket proxy. Node 20 or later, Node built-ins
// only, so a dist folder runs with `node server.mjs` and no npm install. docs/design/browser.md section 8.1.
//
//   node tools/web/server.mjs build-web          (an emscripten build directory: apps/html_web inside)
//   node server.mjs                              (in a dist folder: ninja -C build-web html_web_dist)
//
// One port serves the page, its files and, on WebSocket upgrade, Emscripten's websocket_to_posix_proxy protocol
// (socket_proxy.mjs, path /: the threaded build) or the relay of the single-threaded build (relay.mjs, path /relay),
// through which html_web's own network stack makes TCP connections from this machine. Safe by
// default: loopback only; another address needs an access key or an explicit --public; a per-session token and an
// Origin check on the WebSocket; Host names checked (no DNS rebinding); an egress filter (egress.mjs: ports 80 and 443
// of public addresses, checked on the address connected to); limits on sockets, sessions, message sizes and idle time;
// HTTPS with --cert/--key. Run with --help for the options. It never opens a browser.
import { createHash, createHmac, randomBytes, timingSafeEqual } from 'node:crypto';
import { createReadStream, createWriteStream, existsSync, readFileSync, realpathSync, statSync } from 'node:fs';
import { createServer as createHttpServer } from 'node:http';
import { createServer as createHttpsServer } from 'node:https';
import { isIP } from 'node:net';
import { dirname, extname, join, resolve, sep } from 'node:path';
import { pipeline } from 'node:stream/promises';
import { fileURLToPath } from 'node:url';
import { createGzip, constants as zlibConstants } from 'node:zlib';
import { EgressPolicy, formatIPv6, parseIPv6 } from './egress.mjs';
import { RelaySession } from './relay.mjs';
import { Accounting, ProxySession } from './socket_proxy.mjs';
import { WebSocketConnection, acceptKey, checkUpgradeHeaders } from './websocket.mjs';

const HERE = dirname(fileURLToPath(import.meta.url));

export const USAGE = `usage: node server.mjs [DIR] [options]

DIR is a dist folder (default: the folder of server.mjs) or an emscripten build directory (apps/html_web inside).

  --host ADDR            address to listen on (default 127.0.0.1). Anything but loopback needs --access-key or --public
  --port N               port (default 8000; 0 picks a free one)
  --access-key KEY       a key the page asks for once (a cookie keeps it); checked on every file and the WebSocket.
                         Prefer the environment variable CPP_HTML_ACCESS_KEY or --access-key-file FILE: command lines
                         are visible to other users of the machine. At least 16 characters.
  --public               allow a non-loopback address without an access key (prints a warning)
  --allowed-host NAME    a host name the server answers to (repeatable; comma lists too). Loopback names and IP
                         literals are always accepted; any other name (for example behind a reverse proxy) must be named
  --cert FILE --key FILE serve HTTPS (and the WebSocket as wss on the same port)
  --trust-proxy          behind a reverse proxy on this machine: take the client address from X-Forwarded-For and the
                         scheme from X-Forwarded-Proto (only from loopback peers). Needs an access key or --public
  --allow-ports LIST     ports the proxy may connect to (default 80,443; e.g. 80,443,8080 or 8000-8100 or all)
  --allow-private        let the proxy connect to loopback, private, link-local and other non-public addresses
  --max-sockets-per-session N (64)  --max-sockets-per-ip N (128)  --max-sockets N (1024)
  --max-sessions-per-ip N (8)       --max-sessions N (64)           --max-message BYTES (4194304)
  --max-connections-per-ip N (32)   (HTTP and WebSocket connections at once; IPv6 clients count per /64)
  --idle-timeout SECONDS (300)      --connect-timeout SECONDS (30)
  --session-evict-idle SECONDS (60) at a session limit, a session with no sockets and no calls this long makes room
  --pages DIR            also serve DIR under /pages/ (tests)
  --json                 print one JSON line {url, port, pid} when listening
  --log LEVEL            quiet, info (default) or debug
  --precompress DIR      write .gz copies of the html_web files in DIR and exit (the dist target does this)
  --help`;

const TYPES = {
  '.html': 'text/html; charset=utf-8', '.htm': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8',
  '.mjs': 'text/javascript; charset=utf-8', '.wasm': 'application/wasm', '.data': 'application/octet-stream',
  '.css': 'text/css; charset=utf-8', '.json': 'application/json', '.svg': 'image/svg+xml', '.png': 'image/png',
  '.jpg': 'image/jpeg', '.jpeg': 'image/jpeg', '.gif': 'image/gif', '.webp': 'image/webp', '.txt': 'text/plain; charset=utf-8',
  '.xml': 'application/xml', '.xhtml': 'application/xhtml+xml', '.woff': 'font/woff', '.woff2': 'font/woff2', '.ttf': 'font/ttf',
  '.otf': 'font/otf', '.ico': 'image/x-icon', '.bmp': 'image/bmp', '.avif': 'image/avif', '.mp4': 'video/mp4', '.webm': 'video/webm',
};
const APP_FILES = ['html_web.js', 'html_web.wasm', 'html_web.data'];
// The single-threaded build (pages that are not cross-origin isolated: plain HTTP from another machine), served when
// present; it loads html_web.data too.
const ST_FILES = ['html_web_st.js', 'html_web_st.wasm'];
const COOKIE = 'cpp_html_access';
const WS_HIGH_WATER = 4 << 20;  // bytes queued to a WebSocket before its session stops answering recvs

// --- configuration ------------------------------------------------------------------------------------------------------
const isLoopbackHost = (h) => h === 'localhost' || h === '::1' || h === '[::1]' || /^127\.\d+\.\d+\.\d+$/.test(h);

// The key a client address is counted under: IPv4 (also IPv4-mapped) as is, IPv6 by its /64 (one host usually has one).
export function clientKey(ip) {
  const a = String(ip || '').replace(/^::ffff:(?=\d+\.\d+\.\d+\.\d+$)/i, '');
  if (isIP(a) !== 6) return a;
  const b = parseIPv6(a);
  return b ? `${formatIPv6(b).split(':').slice(0, 4).join(':')}::/64` : a;
}

export function parseArgs(argv, env = process.env) {
  const cfg = {
    dir: null, host: '127.0.0.1', port: 8000, accessKey: env.CPP_HTML_ACCESS_KEY || null, public: false, allowedHosts: [],
    cert: null, key: null, trustProxy: false, allowPorts: '80,443', allowPrivate: false, maxSocketsPerSession: 64,
    maxSocketsPerIp: 128, maxSockets: 1024, maxSessionsPerIp: 8, maxSessions: 64, maxConnectionsPerIp: 32, maxMessage: 4 << 20, idleTimeout: 300,
    sessionEvictIdle: 60,
    connectTimeout: 30, pages: null, json: false, log: 'info', precompress: null, help: false,
  };
  const num = (name, v) => { const n = Number(v); if (!Number.isFinite(n) || n < 0) throw new Error(`${name} wants a number`); return n; };
  for (let i = 0; i < argv.length; ++i) {
    const a = argv[i];
    const value = () => { if (i + 1 >= argv.length) throw new Error(`${a} wants a value`); return argv[++i]; };
    switch (a) {
      case '--host': cfg.host = value(); break;
      case '--port': cfg.port = num(a, value()); break;
      case '--access-key': cfg.accessKey = value(); break;
      case '--access-key-file': cfg.accessKey = readFileSync(value(), 'utf8').trim(); break;
      case '--public': cfg.public = true; break;
      case '--allowed-host': cfg.allowedHosts.push(...value().split(',').map((s) => s.trim().toLowerCase()).filter(Boolean)); break;
      case '--cert': cfg.cert = value(); break;
      case '--key': cfg.key = value(); break;
      case '--trust-proxy': cfg.trustProxy = true; break;
      case '--allow-ports': cfg.allowPorts = value(); break;
      case '--allow-private': cfg.allowPrivate = true; break;
      case '--max-sockets-per-session': cfg.maxSocketsPerSession = num(a, value()); break;
      case '--max-sockets-per-ip': cfg.maxSocketsPerIp = num(a, value()); break;
      case '--max-sockets': cfg.maxSockets = num(a, value()); break;
      case '--max-sessions-per-ip': cfg.maxSessionsPerIp = num(a, value()); break;
      case '--max-sessions': cfg.maxSessions = num(a, value()); break;
      case '--max-message': cfg.maxMessage = num(a, value()); break;
      case '--max-connections-per-ip': cfg.maxConnectionsPerIp = num(a, value()); break;
      case '--idle-timeout': cfg.idleTimeout = num(a, value()); break;
      case '--session-evict-idle': cfg.sessionEvictIdle = num(a, value()); break;
      case '--connect-timeout': cfg.connectTimeout = num(a, value()); break;
      case '--pages': cfg.pages = value(); break;
      case '--json': cfg.json = true; break;
      case '--log': cfg.log = value(); break;
      case '--precompress': cfg.precompress = value(); break;
      case '--help': case '-h': cfg.help = true; break;
      default:
        if (a.startsWith('-') || cfg.dir) throw new Error(`unknown argument ${a}`);
        cfg.dir = a;
    }
  }
  return cfg;
}

// Errors (the server must not start) and warnings for a configuration.
export function checkConfig(cfg) {
  const errors = [], warnings = [];
  const exposed = !isLoopbackHost(cfg.host.toLowerCase());
  const namedHosts = cfg.allowedHosts.filter((h) => !isLoopbackHost(h) && !isIP(h.replace(/^\[|\]$/g, '')));
  if (cfg.accessKey !== null && cfg.accessKey.length < 16) errors.push('the access key must have at least 16 characters');
  if (exposed && !cfg.accessKey && !cfg.public) {
    errors.push(`--host ${cfg.host} makes the server and its socket proxy reachable from other machines: give an access key ` +
                '(CPP_HTML_ACCESS_KEY, --access-key-file or --access-key) or --public');
  }
  if (!exposed && namedHosts.length && !cfg.accessKey && !cfg.public) {
    errors.push(`--allowed-host ${namedHosts.join(',')} serves other machines (a reverse proxy): give an access key or --public`);
  }
  if (cfg.trustProxy && !cfg.accessKey && !cfg.public) {
    errors.push('--trust-proxy serves other machines through a reverse proxy: give an access key or --public');
  }
  if (!!cfg.cert !== !!cfg.key) errors.push('--cert and --key go together');
  if (!['quiet', 'info', 'debug'].includes(cfg.log)) errors.push('--log is quiet, info or debug');
  try { new EgressPolicy({ allowPorts: cfg.allowPorts }); } catch (e) { errors.push(e.message); }
  if (cfg.pages && !existsSync(cfg.pages)) errors.push(`no directory ${cfg.pages}`);
  if (cfg.public && !cfg.accessKey) {
    warnings.push('WARNING: --public: anyone who can reach this server can use its socket proxy to make TCP connections from ' +
                  'this machine (to the ports and addresses the egress filter allows). Prefer an access key.');
  }
  if ((exposed || namedHosts.length) && !cfg.cert && !cfg.trustProxy) {
    warnings.push('WARNING: plain HTTP to other machines: the access key, the login cookie and the session token travel ' +
                  'unencrypted, so anyone on the network path can read them and use this server\'s relay. html_web\'s ' +
                  'own TLS keeps https sites\' contents from eavesdroppers only: an attacker who can modify traffic ' +
                  '(public Wi-Fi, a hostile proxy) can replace the page and its .js/.wasm and read everything browsed ' +
                  'and typed in html_web, https sites and passwords included. Prefer HTTPS (--cert/--key, or a TLS ' +
                  'reverse proxy with --trust-proxy).');
    warnings.push('note: without HTTPS, browsers on other machines give the page no SharedArrayBuffer, so it runs ' +
                  'html_web\'s single-threaded build (slower page loads; the threaded build needs HTTPS or localhost)');
  }
  if (cfg.allowPrivate) warnings.push('note: --allow-private: the proxy may connect to this machine and its private networks');
  return { errors, warnings };
}

// Where the page and its files are: a dist folder (index.html) or a build directory (apps/html_web/html_web.html).
export function findApp(dir) {
  for (const d of [dir, join(dir, 'apps', 'html_web')]) {
    if (!APP_FILES.every((f) => existsSync(join(d, f)))) continue;
    for (const page of ['index.html', 'html_web.html']) if (existsSync(join(d, page))) return { dir: resolve(d), page };
  }
  return null;
}

// --- helpers -------------------------------------------------------------------------------------------------------------
const sha = (s) => createHash('sha256').update(s).digest();
const sameSecret = (a, b) => typeof a === 'string' && typeof b === 'string' && timingSafeEqual(sha(a), sha(b));

function parseHostHeader(value) {
  if (typeof value !== 'string' || !value || value.length > 300) return null;
  const m = /^(\[[0-9a-fA-F:.]+\]|[^:\[\]]+)(?::(\d{1,5}))?$/.exec(value.trim());
  if (!m) return null;
  return { hostname: m[1].toLowerCase().replace(/\.$/, ''), port: m[2] ? Number(m[2]) : null };
}

function parseCookies(header) {
  const out = {};
  for (const part of String(header || '').split(';')) {
    const i = part.indexOf('=');
    if (i > 0) out[part.slice(0, i).trim()] = part.slice(i + 1).trim();
  }
  return out;
}

const securityHeaders = {
  'Cross-Origin-Opener-Policy': 'same-origin',
  'Cross-Origin-Embedder-Policy': 'require-corp',
  'Cross-Origin-Resource-Policy': 'same-origin',
  'X-Content-Type-Options': 'nosniff',
  'Referrer-Policy': 'no-referrer',
};

function loginPage(next, message) {
  const esc = (s) => String(s).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);
  return `<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>cpp_html</title><style>body{font:15px system-ui,sans-serif;display:flex;min-height:90vh;align-items:center;justify-content:center;margin:0;background:#f1f3f4}
form{background:#fff;padding:24px 28px;border-radius:12px;box-shadow:0 1px 4px #0003;display:flex;flex-direction:column;gap:12px;width:min(320px,80vw)}
input{font:inherit;padding:8px 10px;border:1px solid #c4c7c5;border-radius:6px}button{font:inherit;padding:8px;border:0;border-radius:6px;background:#1a73e8;color:#fff}
p{margin:0;color:#5f6368}.e{color:#c5221f}</style></head><body><form method="post" action="/__login">
<p>This html_web server asks for its access key.</p>${message ? `<p class="e">${esc(message)}</p>` : ''}
<input type="password" name="key" autocomplete="current-password" placeholder="Access key" autofocus required>
<input type="hidden" name="next" value="${esc(next)}"><button>Open</button></form></body></html>`;
}

// A same-origin path to go to after logging in.
const safeNext = (n) => (typeof n === 'string' && /^\/(?![/\\])[^\s\\]*$/.test(n) && n.length < 4096 ? n : '/');

// --- the server ----------------------------------------------------------------------------------------------------------
// Starts listening; resolves with {server, port, url, close()}. `cfg` as parseArgs returns it (dir required).
export async function startServer(cfg, { log: logSink } = {}) {
  const levels = { quiet: 0, info: 1, debug: 2 };
  const log = (level, text) => {
    if (levels[level] > levels[cfg.log]) return;
    (logSink || ((t) => console.error(t)))(`${new Date().toISOString()} ${text}`);
  };
  const app = findApp(cfg.dir);
  if (!app) throw new Error(`no html_web files (${APP_FILES.join(', ')} and index.html or html_web.html) in ${cfg.dir} or ${join(cfg.dir, 'apps', 'html_web')}`);
  const pagesRoot = cfg.pages ? realpathSync(cfg.pages) : null;
  const policy = new EgressPolicy({ allowPorts: cfg.allowPorts, allowPrivate: cfg.allowPrivate });
  const accounting = new Accounting({ maxSocketsPerIp: cfg.maxSocketsPerIp, maxSockets: cfg.maxSockets });
  const token = randomBytes(24).toString('base64url');  // 192 bits, [A-Za-z0-9_-]
  const accessCookie = cfg.accessKey ? createHmac('sha256', cfg.accessKey).update('cpp_html access v1').digest('base64url') : null;
  const tls = !!cfg.cert;
  const allowedNames = new Set(['localhost', '127.0.0.1', '[::1]', ...cfg.allowedHosts.map((h) => (isIP(h) === 6 ? `[${h}]` : h))]);
  const sessions = new Set(), sessionsByIp = new Map(), loginFailures = new Map(), connectionsByIp = new Map(), refusalLogged = new Set();
  let port = cfg.port;

  const hostOk = (h) => !!h && (allowedNames.has(h.hostname) || isIP(h.hostname.replace(/^\[|\]$/g, '')) !== 0 ||
                                 h.hostname.endsWith('.localhost'));
  const loopbackPeer = (sock) => isLoopbackHost(String(sock.remoteAddress || '').replace(/^::ffff:/, ''));
  const fromProxy = (req) => cfg.trustProxy && loopbackPeer(req.socket);
  // The client's address (counted by clientKey) and whether the browser's request was https.
  const clientIp = (req) => {
    const peer = req.socket.remoteAddress || '';
    if (fromProxy(req)) {
      const fwd = String(req.headers['x-forwarded-for'] || '').split(',').map((s) => s.trim()).filter(Boolean);
      if (fwd.length && isIP(fwd[fwd.length - 1])) return clientKey(fwd[fwd.length - 1]);
    }
    return clientKey(peer);
  };
  const secureRequest = (req) => tls || (fromProxy(req) && String(req.headers['x-forwarded-proto'] || '').split(',')[0].trim() === 'https');
  // A reverse proxy in front of a server started without --trust-proxy and without an access key: every client would
  // look like this machine, the Host check would see the proxy's rewritten Host, and the relay would be public.
  const unconfiguredProxy = (req) => !cfg.trustProxy && !cfg.accessKey && !cfg.public && loopbackPeer(req.socket) &&
    (req.headers['x-forwarded-for'] !== undefined || req.headers['x-real-ip'] !== undefined || req.headers.forwarded !== undefined);
  const proxyRefusal = 'refused a request forwarded by a reverse proxy: start server.mjs with --trust-proxy and an access key ' +
                       '(README.txt, "Behind a reverse proxy")';
  const hasAccess = (req) => !accessCookie || sameSecret(parseCookies(req.headers.cookie)[COOKIE], accessCookie);

  function send(res, status, body = '', headers = {}) {
    const b = Buffer.from(body);
    res.writeHead(status, { ...securityHeaders, 'Content-Type': 'text/plain; charset=utf-8', 'Content-Length': b.length, 'Cache-Control': 'no-store', ...headers });
    res.end(res.req.method === 'HEAD' ? undefined : b);
  }

  async function sendFile(req, res, file, extraHeaders = {}) {
    let st;
    try { st = statSync(file); } catch { return send(res, 404, 'not found\n'); }
    if (!st.isFile()) return send(res, 404, 'not found\n');
    const etag = `"${st.size.toString(16)}-${Math.floor(st.mtimeMs).toString(16)}"`;
    const headers = { ...securityHeaders, 'Content-Type': TYPES[extname(file).toLowerCase()] || 'application/octet-stream',
                      'Cache-Control': 'no-cache', ETag: etag, Vary: 'Accept-Encoding', ...extraHeaders };
    if (req.headers['if-none-match'] === etag) { res.writeHead(304, headers); return res.end(); }
    let path = file, size = st.size;
    if (/\bgzip\b/.test(String(req.headers['accept-encoding'] || ''))) {
      try {
        const gz = statSync(`${file}.gz`);
        if (gz.isFile() && gz.mtimeMs >= st.mtimeMs) { path = `${file}.gz`; size = gz.size; headers['Content-Encoding'] = 'gzip'; }
      } catch {}
    }
    headers['Content-Length'] = size;
    res.writeHead(200, headers);
    if (req.method === 'HEAD') return res.end();
    try { await pipeline(createReadStream(path, { highWaterMark: 1 << 20 }), res); } catch { res.destroy(); }
  }

  // /pages/<segments>: each segment decoded on its own; nothing that could leave the directory or name a hidden file.
  function pagesFile(rawPath) {
    const segs = rawPath.slice('/pages/'.length).split('/');
    const out = [];
    for (const raw of segs) {
      let s;
      try { s = decodeURIComponent(raw); } catch { return null; }
      if (!s || s === '.' || s === '..' || s.startsWith('.') || /[\/\\\0:]/.test(s)) return null;
      out.push(s);
    }
    let full;
    try { full = realpathSync(join(pagesRoot, ...out)); } catch { return null; }
    return full.startsWith(pagesRoot + sep) ? full : null;
  }

  async function login(req, res, ip) {
    const now = Date.now();
    const f = loginFailures.get(ip);
    if (f && f.until > now && f.count >= 10) return send(res, 429, 'too many attempts; wait ten minutes\n');
    let body = '';
    for await (const chunk of req) {
      body += chunk;
      if (body.length > 4096) return send(res, 413, 'too large\n');
    }
    const form = new URLSearchParams(body);
    const next = safeNext(form.get('next'));
    if (!sameSecret(form.get('key') || '', cfg.accessKey)) {
      const e = f && f.until > now ? f : { count: 0, until: now + 600000 };
      ++e.count;
      loginFailures.delete(ip);
      loginFailures.set(ip, e);  // the newest last: the oldest go first when the map is full
      for (const k of loginFailures.keys()) { if (loginFailures.size <= 10000) break; loginFailures.delete(k); }
      log('info', `access key refused from ${ip}`);
      return send(res, 403, loginPage(next, 'That is not the access key.'), { 'Content-Type': 'text/html; charset=utf-8',
                  'Content-Security-Policy': "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'" });
    }
    loginFailures.delete(ip);
    const cookie = `${COOKIE}=${accessCookie}; Path=/; HttpOnly; SameSite=Strict; Max-Age=2592000${secureRequest(req) ? '; Secure' : ''}`;
    res.writeHead(303, { ...securityHeaders, Location: next, 'Set-Cookie': cookie, 'Content-Length': 0, 'Cache-Control': 'no-store' });
    res.end();
  }

  async function onRequest(req, res) {
    const ip = clientIp(req);
    if (unconfiguredProxy(req)) { log('info', proxyRefusal); return send(res, 403, 'this server is not configured for a reverse proxy\n'); }
    const host = parseHostHeader(req.headers.host);
    if (!hostOk(host)) { log('info', `refused a request from ${ip}: Host not served`); return send(res, 403, 'this server does not answer to that host name\n'); }
    if (typeof req.url !== 'string' || !req.url.startsWith('/') || req.url.startsWith('//')) return send(res, 400, 'bad request\n');
    const q = req.url.indexOf('?');
    const rawPath = q < 0 ? req.url : req.url.slice(0, q), query = q < 0 ? '' : req.url.slice(q + 1);
    if (rawPath.includes('\\')) return send(res, 400, 'bad request\n');
    if (accessCookie) {
      if (rawPath === '/__login' && req.method === 'POST') return login(req, res, ip);
      if (!hasAccess(req)) {
        return send(res, 401, loginPage(safeNext(req.url)), { 'Content-Type': 'text/html; charset=utf-8',
                    'Content-Security-Policy': "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'" });
      }
    }
    if (req.method !== 'GET' && req.method !== 'HEAD') return send(res, 405, 'method not allowed\n', { Allow: 'GET, HEAD' });
    if (rawPath === '/') {
      // The page with this session's proxy parameters (the shell rewrites the bridge address to this origin).
      const params = new URLSearchParams(query);
      params.delete('proxy');
      params.delete('token');
      params.set('proxy', String(port));
      params.set('token', token);
      return send(res, 302, '', { Location: `/html_web.html?${params}` });
    }
    if (rawPath === '/html_web.html' || rawPath === '/index.html') {
      return sendFile(req, res, join(app.dir, app.page), { 'Content-Security-Policy': "frame-ancestors 'none'; object-src 'none'; base-uri 'none'" });
    }
    if (APP_FILES.includes(rawPath.slice(1)) || ST_FILES.includes(rawPath.slice(1))) return sendFile(req, res, join(app.dir, rawPath.slice(1)));
    if (pagesRoot && rawPath.startsWith('/pages/')) {
      const file = pagesFile(rawPath);
      return file ? sendFile(req, res, file) : send(res, 404, 'not found\n');
    }
    return send(res, 404, 'not found\n');
  }

  function onUpgrade(req, socket, head) {
    socket.on('error', () => {});
    const ip = clientIp(req);
    const deny = (status, why) => {
      log('info', `refused a WebSocket from ${ip}: ${why}`);
      socket.end(`HTTP/1.1 ${status}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n`);
      setTimeout(() => socket.destroy(), 1000).unref();
    };
    if (unconfiguredProxy(req)) { log('info', proxyRefusal); return deny('403 Forbidden', 'unconfigured reverse proxy'); }
    const host = parseHostHeader(req.headers.host);
    if (!hostOk(host)) return deny('403 Forbidden', 'Host not served');
    const url = typeof req.url === 'string' ? req.url : '';
    const q = url.indexOf('?');
    // `/`: the threaded build's socket bridge (socket_proxy.mjs); `/relay`: the single-threaded build's relay (relay.mjs).
    const path = q < 0 ? url : url.slice(0, q);
    if (path !== '/' && path !== '/relay') return deny('404 Not Found', 'not the bridge path');
    const params = new URLSearchParams(q < 0 ? '' : url.slice(q + 1));
    if (!sameSecret(params.get('token') || '', token)) return deny('403 Forbidden', 'wrong or missing token');
    // The Origin must be this server as the browser sees it: scheme, host and port (defaults filled in) all equal.
    let origin = null;
    try { origin = new URL(String(req.headers.origin)); } catch {}
    const bare = (h) => h.replace(/^\[|\]$/g, '').toLowerCase().replace(/\.$/, '');
    const scheme = secureRequest(req) ? 'https:' : 'http:', defaultPort = scheme === 'https:' ? 443 : 80;
    if (!origin || origin.protocol !== scheme || bare(origin.hostname) !== bare(host.hostname) ||
        Number(origin.port || defaultPort) !== (host.port ?? defaultPort)) {
      return deny('403 Forbidden', 'Origin is not this server');
    }
    if (!hasAccess(req)) return deny('401 Unauthorized', 'no access key');
    const upgrade = checkUpgradeHeaders(req);
    if (upgrade.error) return deny('400 Bad Request', upgrade.error);
    if (sessions.size >= cfg.maxSessions) evictIdle(null);
    if ((sessionsByIp.get(ip) || 0) >= cfg.maxSessionsPerIp) evictIdle(ip);
    if (sessions.size >= cfg.maxSessions) return deny('503 Service Unavailable', 'too many sessions');
    if ((sessionsByIp.get(ip) || 0) >= cfg.maxSessionsPerIp) return deny('429 Too Many Requests', 'too many sessions from this address');

    const offered = String(req.headers['sec-websocket-protocol'] || '').split(',').map((s) => s.trim());
    socket.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n' +
                 `Sec-WebSocket-Accept: ${acceptKey(upgrade.key)}\r\n` + (offered.includes('binary') ? 'Sec-WebSocket-Protocol: binary\r\n' : '') + '\r\n');
    const ws = new WebSocketConnection(socket, head, { maxMessage: cfg.maxMessage });
    sessionsByIp.set(ip, (sessionsByIp.get(ip) || 0) + 1);
    const started = Date.now();
    const sessionOptions = {
      policy, accounting, clientIp: ip, maxSockets: cfg.maxSocketsPerSession, idleTimeoutMs: cfg.idleTimeout * 1000,
      connectTimeoutMs: cfg.connectTimeout * 1000, lingerMs: cfg.lingerMs, log, writable: () => ws.bufferedAmount < WS_HIGH_WATER,
      flow: (blocked) => (blocked ? ws.pause('send') : ws.resume('send')),
      onViolation: (why) => { log('info', `closing the session of ${ip}: ${why}`); ws.close(1008, why); },
    };
    const relay = path === '/relay';
    const session = relay ? new RelaySession((b) => ws.send(b), sessionOptions) : new ProxySession((b) => ws.send(b), sessionOptions);
    session.ws = ws;
    session.ip = ip;
    sessions.add(session);
    log('info', `${relay ? 'relay ' : ''}session from ${ip} opened (${sessions.size} open)`);
    ws.on('message', (data, binary) => {
      if (!binary) { session.o.onViolation('text message'); return; }
      session.handle(data);
    });
    socket.on('drain', () => session.flush());
    ws.on('protocolError', (why) => log('info', `WebSocket of ${ip}: ${why}`));
    ws.on('error', (e) => log('debug', `WebSocket of ${ip}: ${e.code || e.message}`));
    session.end = (code) => {
      if (!sessions.has(session)) return;
      session.close();
      sessions.delete(session);
      const n = (sessionsByIp.get(ip) || 1) - 1;
      if (n > 0) sessionsByIp.set(ip, n); else sessionsByIp.delete(ip);
      const s = session.stats;
      log('info', `session from ${ip} closed (${code}) after ${Math.round((Date.now() - started) / 1000)} s: ${s.calls} calls, ` +
                  `${s.connects} connections, ${s.blocked} refused by the egress filter, ${s.bytesUp} bytes up, ${s.bytesDown} down`);
    };
    ws.on('close', (code) => session.end(code));
  }

  // At a session limit, the session of `ip` (or any) longest idle (no sockets, no calls for a minute) makes room.
  function evictIdle(ip) {
    let oldest = null, longest = Math.max(1, cfg.sessionEvictIdle * 1000);
    const now = Date.now();
    for (const s of sessions) {
      const idle = s.idleFor(now);
      if (!s.ws.closing && (ip === null || s.ip === ip) && idle >= longest) { oldest = s; longest = idle; }
    }
    if (!oldest) return;
    log('info', `closing an idle session of ${oldest.ip} to make room for a new one`);
    oldest.ws.close(1001, 'idle session closed for a new one');
    oldest.end(1001);  // its place is freed now; the closing handshake finishes on its own
  }

  // Connections at once per client address (a reverse proxy's own connections are not counted: it is the only peer).
  function admit(sock) {
    if (cfg.trustProxy && loopbackPeer(sock)) return true;
    const key = clientKey(sock.remoteAddress);
    const n = (connectionsByIp.get(key) || 0) + 1;
    if (n > cfg.maxConnectionsPerIp) {
      if (!refusalLogged.has(key)) {  // once a minute per address
        log('info', `refused connections from ${key}: more than ${cfg.maxConnectionsPerIp} at once`);
        refusalLogged.add(key);
        setTimeout(() => refusalLogged.delete(key), 60000).unref();
      }
      return false;
    }
    connectionsByIp.set(key, n);
    sock.once('close', () => { const m = (connectionsByIp.get(key) || 1) - 1; if (m > 0) connectionsByIp.set(key, m); else connectionsByIp.delete(key); });
    return true;
  }

  const handler = (req, res) => onRequest(req, res).catch((e) => { log('info', `request failed: ${e.message}`); if (!res.headersSent) send(res, 500, 'error\n'); else res.destroy(); });
  // connectionsCheckingInterval: headersTimeout and requestTimeout are only checked this often (Node's default is 30 s).
  const httpOptions = { headersTimeout: 10000, requestTimeout: 15000, connectionsCheckingInterval: 1000 };
  const server = tls ? createHttpsServer({ ...httpOptions, cert: readFileSync(cfg.cert), key: readFileSync(cfg.key), minVersion: 'TLSv1.2' }, handler)
                     : createHttpServer(httpOptions, handler);
  server.keepAliveTimeout = 5000;
  server.maxHeadersCount = 64;
  server.maxConnections = 1024;
  server.on('connection', (sock) => { if (!admit(sock)) { sock.on('error', () => {}); sock.destroy(); } });
  server.on('upgrade', onUpgrade);
  // A bad or timed-out request: answer and close; a client that does not read the answer is cut off a second later.
  server.on('clientError', (err, socket) => {
    if (socket.writable) {
      socket.end(`HTTP/1.1 ${err.code === 'ERR_HTTP_REQUEST_TIMEOUT' ? '408 Request Timeout' : '400 Bad Request'}\r\nConnection: close\r\n\r\n`);
      setTimeout(() => socket.destroy(), 1000).unref();
    } else socket.destroy();
  });
  await new Promise((res, rej) => { server.once('error', rej); server.listen(cfg.port, cfg.host, () => { server.off('error', rej); res(); }); });
  port = server.address().port;
  const shownHost = isIP(cfg.host) === 6 ? `[${cfg.host}]` : cfg.host === '0.0.0.0' || cfg.host === '::' ? 'localhost' : cfg.host;
  const url = `${tls ? 'https' : 'http'}://${shownHost}:${port}/`;
  log('info', `html_web: serving ${app.dir} at ${url}; egress: ${policy.describe()}`);
  return {
    server, port, url, app, policy,
    sessionCount: () => sessions.size,
    tokenForTests: () => token,
    internalsForTests: () => ({ accounting, sessions }),
    close: () => new Promise((r) => {
      for (const s of sessions) s.close();
      server.close(() => r());
      server.closeAllConnections?.();
    }),
  };
}

// Writes <file>.gz next to each html_web file in `dir` (served when the browser accepts gzip).
export async function precompress(dir) {
  const app = findApp(dir);
  if (!app) throw new Error(`no html_web files in ${dir}`);
  for (const f of [app.page, ...APP_FILES, ...ST_FILES.filter((g) => existsSync(join(app.dir, g)))]) {
    const file = join(app.dir, f);
    await pipeline(createReadStream(file), createGzip({ level: zlibConstants.Z_BEST_COMPRESSION }), createWriteStream(`${file}.gz`));
  }
}

async function main() {
  let cfg;
  try { cfg = parseArgs(process.argv.slice(2)); } catch (e) { console.error(`server.mjs: ${e.message}\n\n${USAGE}`); process.exit(2); }
  if (cfg.help) { console.log(USAGE); return; }
  if (cfg.precompress) { await precompress(resolve(cfg.precompress)); return; }
  cfg.dir = resolve(cfg.dir || HERE);
  const { errors, warnings } = checkConfig(cfg);
  for (const w of warnings) console.error(w);
  if (errors.length) { for (const e of errors) console.error(`server.mjs: ${e}`); process.exit(2); }
  let running;
  try { running = await startServer(cfg); } catch (e) { console.error(`server.mjs: ${e.message}`); process.exit(1); }
  if (cfg.json) console.log(JSON.stringify({ url: running.url, port: running.port, pid: process.pid }));
  else console.log(`html_web: open ${running.url}  (Ctrl-C stops the server)`);
  let stopping = false;
  const stop = () => {
    if (stopping) process.exit(1);
    stopping = true;
    running.close().then(() => process.exit(0));
    setTimeout(() => process.exit(0), 3000).unref();
  };
  process.on('SIGINT', stop);
  process.on('SIGTERM', stop);
}

// Run as a program (also through a symbolic link), not when imported (tools/web/test_server.mjs).
const invoked = (() => { try { return process.argv[1] && realpathSync(process.argv[1]) === realpathSync(fileURLToPath(import.meta.url)); } catch { return false; } })();
if (invoked) main();
