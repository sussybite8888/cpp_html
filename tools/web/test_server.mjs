#!/usr/bin/env node
// test_server.mjs: tests of tools/web/server.mjs without a browser, a wasm build or the internet (loopback only).
//
//   node tools/web/test_server.mjs [--verbose]
//
// Starts server.mjs in this process on fake html_web files, a few times with different options, and talks to it with a
// raw HTTP client and a hand-written WebSocket client that speaks the bridge protocol as html_web does (wasm32 musl
// structures). Covers: RFC 6455 framing (masking, fragmentation, ping/pong, close, size limits, protocol errors); the
// static files (MIME types, COOP/COEP, path traversal in plain, encoded and %00 forms); Host, token, Origin and access key
// checks; the startup policy for non-loopback addresses; the proxy calls (socket with musl constants, connect, send, recv
// with MSG_PEEK/DONTWAIT, shutdown waking a blocked recv, getsockname/getpeername, socket options, getaddrinfo, refused
// calls); the egress filter (every blocked range, a name resolving to 127.0.0.1, blocked ports); limits (sockets per
// session, sessions per address, oversize messages, idle timeout, idle-session eviction, connections per address);
// backpressure (sends to a peer that never reads, pings from a client that never reads, fragment floods); HTTPS with a
// self-signed certificate (openssl). The relay of the single-threaded build (/relay, relay.mjs): the same token, Origin,
// Host and access key checks, open/data/credit/close against an echo server, names resolved by the server, every
// refused range (also through a name resolving to 127.0.0.1) and port, oversize messages, the upload window, the
// download window (credits), streams per session, per address and in all, the idle timeout, CLOSE and a closed
// WebSocket releasing the TCP connections, protocol violations, DATA after the peer closed (no unsent bytes kept), the
// server-wide cap on name lookups at once (proxy and relay).
// Exit status 0 when every check passes. Run it under the machine's memory cap (_tools/memcap.sh).
import { execFileSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { request as httpRequest } from 'node:http';
import { request as httpsRequest } from 'node:https';
import { connect, createServer as createTcpServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { connect as tlsConnect } from 'node:tls';
import { blockedReason, EgressPolicy, parsePorts } from './egress.mjs';
import { checkConfig, clientKey, parseArgs, startServer } from './server.mjs';
import { AF, Accounting, E, EAI, MSG, ProxySession, SOCK, decodeSockaddr, encodeSockaddr } from './socket_proxy.mjs';
import { MAX_DATA, RelaySession, WINDOW, parseRelayReply, relayMessage } from './relay.mjs';
import { decodeServerFrames, encodeClientFrame } from './websocket.mjs';

const verbose = process.argv.includes('--verbose');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failures = 0, checks = 0;
function check(name, ok, detail) {
  ++checks;
  if (!ok) { ++failures; console.log(`FAIL ${name}${detail !== undefined ? `: ${JSON.stringify(detail)}` : ''}`); }
  else if (verbose) console.log(`ok   ${name}`);
}

// --- fixtures -----------------------------------------------------------------------------------------------------------
const tmp = mkdtempSync(join(tmpdir(), 'cpp_html_server_test-'));
const appDir = join(tmp, 'app'), pagesDir = join(tmp, 'pages');
mkdirSync(appDir);
mkdirSync(join(pagesDir, 'basic'), { recursive: true });
writeFileSync(join(appDir, 'index.html'), '<!doctype html><title>shell</title>');
writeFileSync(join(appDir, 'html_web.js'), '// js');
writeFileSync(join(appDir, 'html_web.wasm'), Buffer.from([0, 0x61, 0x73, 0x6d, 1, 0, 0, 0]));
writeFileSync(join(appDir, 'html_web.data'), Buffer.alloc(1000, 7));
writeFileSync(join(appDir, 'server.mjs'), '// must never be served');
writeFileSync(join(pagesDir, 'basic', 'hello.html'), '<p>hello');
writeFileSync(join(pagesDir, '.hidden'), 'secret');
writeFileSync(join(tmp, 'outside.txt'), 'outside');

const quietLog = [];
const base = (extra = []) => {
  const cfg = parseArgs([appDir, '--port', '0', '--log', 'debug', ...extra], {});
  return cfg;
};
async function start(extra, env) {
  const cfg = base(extra);
  if (env?.accessKey) cfg.accessKey = env.accessKey;
  if (env?.lingerMs) cfg.lingerMs = env.lingerMs;  // no option: the 10 s default, shortened for the test
  return startServer(cfg, { log: (t) => { if (quietLog.length < 2000) quietLog.push(t); if (verbose) console.log(`  server: ${t}`); } });
}

// --- HTTP ---------------------------------------------------------------------------------------------------------------
function http(srv, path, { method = 'GET', headers = {}, body = null, raw = false } = {}) {
  const u = new URL(srv.url);
  if (raw) {  // a request line written byte for byte (paths node's client would normalise)
    return new Promise((res) => {
      const sock = srv.tls ? tlsConnect({ host: '127.0.0.1', port: srv.port, rejectUnauthorized: false }) : connect({ host: '127.0.0.1', port: srv.port });
      let data = '';
      const hostLine = headers.Host === '' ? '' : `Host: ${headers.Host || u.host}\r\n`;
      sock.on(srv.tls ? 'secureConnect' : 'connect', () => sock.write(`${method} ${path} HTTP/1.1\r\n${hostLine}Connection: close\r\n\r\n`));
      sock.on('data', (d) => { data += d.toString('latin1'); });
      sock.on('end', () => res({ status: Number(data.slice(9, 12)), text: data }));
      sock.on('error', (e) => res({ status: 0, text: String(e) }));
    });
  }
  return new Promise((res, rej) => {
    const req = (srv.tls ? httpsRequest : httpRequest)({ host: '127.0.0.1', port: srv.port, path, method, headers: { Host: u.host, ...headers }, rejectUnauthorized: false }, (r) => {
      const parts = [];
      r.on('data', (d) => parts.push(d));
      r.on('end', () => res({ status: r.statusCode, headers: r.headers, body: Buffer.concat(parts).toString() }));
    });
    req.on('error', rej);
    req.end(body);
  });
}

// --- a WebSocket client speaking the bridge protocol ------------------------------------------------------------------
function ws(srv, { path = null, origin = undefined, host = undefined, cookie = null, extraHeaders = '' } = {}) {
  const u = new URL(srv.url);
  path ??= `/?token=${srv.tokenForTests()}`;
  origin = origin === undefined ? u.origin : origin;
  return new Promise((res) => {
    const sock = srv.tls ? tlsConnect({ host: '127.0.0.1', port: srv.port, rejectUnauthorized: false }) : connect({ host: '127.0.0.1', port: srv.port });
    let buf = Buffer.alloc(0), status = null;
    const client = { sock, frames: [], waiters: [], replies: new Map(), closed: false, closeCode: null };
    client.send = (opcode, payload, o) => sock.write(encodeClientFrame(opcode, payload, o));
    client.nextFrame = (ms = 3000) => new Promise((r) => {
      if (client.frames.length) return r(client.frames.shift());
      const t = setTimeout(() => { client.waiters.splice(client.waiters.indexOf(w), 1); r(null); }, ms);
      const w = (f) => { clearTimeout(t); r(f); };
      client.waiters.push(w);
    });
    const deliver = (f) => {
      if (f.opcode === 0x8) { client.closed = true; client.closeCode = f.payload.length >= 2 ? f.payload.readUInt16BE(0) : 1005; }
      if (f.opcode === 0x2 && f.payload.length >= 4) {
        const id = f.payload.readInt32LE(0), w = client.replies.get(id);
        if (w) { client.replies.delete(id); w(f.payload); return; }
      }
      const w = client.waiters.shift();
      if (w) w(f); else client.frames.push(f);
    };
    sock.on(srv.tls ? 'secureConnect' : 'connect', () => {
      sock.write(`GET ${path} HTTP/1.1\r\nHost: ${host ?? u.host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n` +
                 `Sec-WebSocket-Version: 13\r\n${origin ? `Origin: ${origin}\r\n` : ''}${cookie ? `Cookie: ${cookie}\r\n` : ''}${extraHeaders}\r\n`);
    });
    sock.on('data', (d) => {
      buf = Buffer.concat([buf, d]);
      if (status === null) {
        const end = buf.indexOf('\r\n\r\n');
        if (end < 0) return;
        status = Number(buf.subarray(9, 12).toString());
        client.status = status;
        client.handshake = buf.subarray(0, end).toString();
        buf = buf.subarray(end + 4);
        res(client);
      }
      const { frames, rest } = decodeServerFrames(buf);
      buf = Buffer.from(rest);
      for (const f of frames) deliver(f);
    });
    sock.on('close', () => { client.closed = true; for (const w of client.waiters.splice(0)) w(null); for (const w of client.replies.values()) w(null); client.replies.clear(); if (status === null) res({ status: 0 }); });
    sock.on('error', () => {});
  });
}

let nextCall = 1000;
function call(client, fn, ints = [], tail = null, ms = 4000) {
  const id = nextCall++;
  const head = Buffer.alloc(8 + ints.length * 4);
  head.writeInt32LE(id, 0);
  head.writeInt32LE(fn, 4);
  ints.forEach((v, i) => head.writeInt32LE(v | 0, 8 + i * 4));
  const msg = tail ? Buffer.concat([head, tail]) : head;
  return new Promise((res) => {
    const t = setTimeout(() => { client.replies.delete(id); res(null); }, ms);
    client.replies.set(id, (b) => { clearTimeout(t); res(b && { callId: b.readInt32LE(0), ret: b.readInt32LE(4), errno: b.readInt32LE(8), body: b.subarray(12), size: b.length }); });
    client.send(0x2, msg);
  });
}
const P = {
  socket: (c, domain = AF.INET, type = SOCK.STREAM, protocol = 0) => call(c, MSG.SOCKET, [domain, type, protocol]),
  connect: (c, fd, address, port, ms) => { const sa = encodeSockaddr(address, port); return call(c, MSG.CONNECT, [fd, sa.length], sa, ms); },
  send: (c, fd, data, flags = 0) => call(c, MSG.SEND, [fd, Buffer.byteLength(data), flags], Buffer.from(data)),
  recv: (c, fd, len, flags = 0, ms) => call(c, MSG.RECV, [fd, len, flags], null, ms),
  shutdown: (c, fd, how) => call(c, MSG.SHUTDOWN, [fd, how]),
  name: (c, fd, peer) => call(c, peer ? MSG.GETPEERNAME : MSG.GETSOCKNAME, [fd, 256]),
  getsockopt: (c, fd, level, name) => call(c, MSG.GETSOCKOPT, [fd, level, name, 4]),
  setsockopt: (c, fd, level, name, value) => { const v = Buffer.alloc(4); v.writeInt32LE(value); return call(c, MSG.SETSOCKOPT, [fd, level, name, 4], v); },
  getaddrinfo: (c, node, service, hints = null, ms) => {
    const b = Buffer.alloc(2048 + 128 + 20);
    b.write(node, 0); b.write(service, 2048);
    if (hints) { b.writeInt32LE(1, 2176); b.writeInt32LE(hints.flags || 0, 2180); b.writeInt32LE(hints.family || 0, 2184); b.writeInt32LE(hints.socktype || 0, 2188); b.writeInt32LE(hints.protocol || 0, 2192); }
    return call(c, MSG.GETADDRINFO, [], b, ms);
  },
};
function gaiEntries(r) {
  const count = r.body.readInt32LE(2048), out = [];
  let o = 2052;
  for (let i = 0; i < count; ++i) {
    const len = r.body.readInt32LE(o + 16);
    out.push({ family: r.body.readInt32LE(o + 4), socktype: r.body.readInt32LE(o + 8), protocol: r.body.readInt32LE(o + 12), ...decodeSockaddr(r.body.subarray(o + 20, o + 20 + len)) });
    o += 20 + len;
  }
  return out;
}

// A TCP echo server on loopback; `hold` keeps what it receives until told, `silent` never answers.
function echoServer() {
  const conns = new Set();
  const srv = createTcpServer({ allowHalfOpen: true }, (c) => {
    conns.add(c);
    c.on('data', (d) => { if (!srv.silent) c.write(d); });
    c.on('end', () => c.end());
    c.on('error', () => {});
    c.on('close', () => conns.delete(c));
  });
  return new Promise((r) => srv.listen(0, '127.0.0.1', () => { srv.port = srv.address().port; srv.conns = conns; r(srv); }));
}

// --- the tests ----------------------------------------------------------------------------------------------------------
async function testEgressUnits() {
  const blocked = ['0.0.0.0', '0.1.2.3', '10.0.0.1', '10.255.255.255', '100.64.0.1', '100.127.255.255', '127.0.0.1', '127.255.0.1',
    '169.254.169.254', '169.254.0.1', '172.16.0.1', '172.31.255.255', '192.0.0.8', '192.0.2.1', '192.88.99.1', '192.168.0.1',
    '198.18.0.1', '198.19.255.255', '198.51.100.1', '203.0.113.1', '224.0.0.1', '239.255.255.250', '240.0.0.1', '255.255.255.255',
    '::', '::1', '::127.0.0.1', '::ffff:127.0.0.1', '::ffff:10.0.0.1', '::ffff:169.254.169.254', '::ffff:0:192.168.1.1', '::ffff:7f00:1',
    '64:ff9b::127.0.0.1', '64:ff9b::a9fe:a9fe', '64:ff9b:1::1', 'fc00::1', 'fd00:ec2::254', 'fe80::1', 'fe80::1%lo0', 'febf::1', 'fec0::1',
    'ff02::1', 'ff05::2', '100::1', '2001::1', '2001:db8::1', '2001:10::1', '2001:20::1', '3fff::1', '2002:7f00:1::', '2002:a9fe:a9fe::1',
    '2002:c0a8:101::1', '4000::1', 'not-an-ip', '1.2.3', ''];
  const allowed = ['1.1.1.1', '8.8.8.8', '93.184.215.14', '100.63.255.255', '100.128.0.0', '172.15.255.255', '172.32.0.0', '192.169.0.1',
    '198.17.255.255', '198.20.0.0', '223.255.255.255', '2606:4700:4700::1111', '2a00:1450:4001:80b::200e', '::ffff:8.8.8.8',
    '64:ff9b::808:808', '2002:808:808::1', '2001:4860:4860::8888'];
  for (const a of blocked) check(`egress blocks ${a}`, blockedReason(a) !== null, blockedReason(a));
  for (const a of allowed) check(`egress allows ${a}`, blockedReason(a) === null, blockedReason(a));
  const p = new EgressPolicy();
  check('egress default ports', p.check('8.8.8.8', 443) === null && p.check('8.8.8.8', 80) === null && p.check('8.8.8.8', 22) !== null &&
        p.check('8.8.8.8', 0) !== null && p.check('8.8.8.8', 8080) !== null);
  const q = new EgressPolicy({ allowPorts: '80,8000-8002', allowPrivate: true });
  check('egress --allow-ports and --allow-private', q.check('127.0.0.1', 8001) === null && q.check('10.0.0.1', 80) === null && q.check('127.0.0.1', 443) !== null);
  let threw = false;
  try { parsePorts('80,abc'); } catch { threw = true; }
  check('egress rejects a bad port list', threw);
}

// SO_RCVTIMEO past setTimeout's range (about 24.8 days) means no timeout, not an immediate one.
function testRcvTimeout() {
  const replies = [];
  const ps = new ProxySession((b) => replies.push(b), {});
  const msg = (fn, ints, tail = Buffer.alloc(0)) => {
    const h = Buffer.alloc(8 + ints.length * 4);
    h.writeInt32LE(1, 0); h.writeInt32LE(fn, 4);
    ints.forEach((v, i) => h.writeInt32LE(v, 8 + i * 4));
    return Buffer.concat([h, tail]);
  };
  ps.handle(msg(MSG.SOCKET, [AF.INET, SOCK.STREAM, 0]));
  const fd = replies[0].readInt32LE(4);
  const tv = (sec, usec) => { const b = Buffer.alloc(16); b.writeBigInt64LE(BigInt(sec), 0); b.writeInt32LE(usec, 8); return b; };
  ps.handle(msg(MSG.SETSOCKOPT, [fd, 1, 20, 16], tv(5, 250000)));
  const normal = ps.get(fd).rcvTimeoutMs;
  ps.handle(msg(MSG.SETSOCKOPT, [fd, 1, 20, 16], tv(1e9, 0)));
  check('SO_RCVTIMEO: 5.25 s, and a huge value means none', normal === 5250 && ps.get(fd).rcvTimeoutMs === 0, [normal, ps.get(fd).rcvTimeoutMs]);
  ps.close();
}

function testConfigPolicy() {
  const run = (args, env = {}) => checkConfig(parseArgs([appDir, ...args], env));
  check('config: loopback needs nothing', run([]).errors.length === 0);
  check('config: 0.0.0.0 without a key is refused', run(['--host', '0.0.0.0']).errors.some((e) => /access key/.test(e)));
  check('config: :: without a key is refused', run(['--host', '::']).errors.length > 0);
  check('config: a LAN address without a key is refused', run(['--host', '192.168.1.5']).errors.length > 0);
  check('config: 0.0.0.0 with a key from the environment', run(['--host', '0.0.0.0'], { CPP_HTML_ACCESS_KEY: 'k'.repeat(24) }).errors.length === 0);
  const pub = run(['--host', '0.0.0.0', '--public']);
  check('config: --public starts with a warning', pub.errors.length === 0 && pub.warnings.some((w) => /WARNING: --public/.test(w)));
  check('config: a short access key is refused', run(['--access-key', 'short']).errors.length > 0);
  check('config: a reverse-proxy name without a key is refused', run(['--allowed-host', 'browser.example.com']).errors.length > 0);
  check('config: --cert without --key', run(['--cert', 'x.pem']).errors.length > 0);
  check('config: --trust-proxy without a key is refused', run(['--trust-proxy']).errors.some((e) => /trust-proxy/.test(e)));
  check('config: --trust-proxy with a key', run(['--trust-proxy'], { CPP_HTML_ACCESS_KEY: 'k'.repeat(24) }).errors.length === 0);
  check('clientKey: IPv6 by /64, IPv4-mapped as IPv4', clientKey('2001:db8:1:2:aaaa::1') === clientKey('2001:db8:1:2:bbbb::2') &&
        clientKey('2001:db8:1:2::1') !== clientKey('2001:db8:1:3::1') && clientKey('::ffff:192.0.2.7') === '192.0.2.7');
  const plainHttp = run(['--host', '0.0.0.0'], { CPP_HTML_ACCESS_KEY: 'k'.repeat(24) }).warnings;
  check('config: non-loopback plain HTTP warns that the key and token travel in clear, and names the single-threaded build',
        plainHttp.some((w) => /WARNING: plain HTTP/.test(w) && /access key/.test(w) && /token/.test(w)) &&
        plainHttp.some((w) => /single-threaded/.test(w)), plainHttp);
  check('config: plain HTTP to other machines still needs a key or --public', run(['--host', '0.0.0.0']).errors.length > 0 &&
        run(['--allowed-host', 'browser.example.com']).errors.length > 0);
  check('config: HTTPS has no plain-HTTP warning', !run(['--host', '0.0.0.0', '--cert', 'c.pem', '--key', 'k.pem'], { CPP_HTML_ACCESS_KEY: 'k'.repeat(24) })
        .warnings.some((w) => /plain HTTP/.test(w)));
}

async function testStatic(srv) {
  const root = await http(srv, '/?url=https%3A%2F%2Fexample.com%2F');
  const loc = new URL(root.headers.location || '/', srv.url);
  check('/ redirects to the page with proxy and token', root.status === 302 && loc.pathname === '/html_web.html' &&
        loc.searchParams.get('token') === srv.tokenForTests() && loc.searchParams.get('proxy') === String(srv.port) &&
        loc.searchParams.get('url') === 'https://example.com/', root.headers.location);
  const page = await http(srv, '/html_web.html');
  check('page: 200, text/html, COOP/COEP/CORP, no referrer', page.status === 200 && /^text\/html/.test(page.headers['content-type']) &&
        page.headers['cross-origin-opener-policy'] === 'same-origin' && page.headers['cross-origin-embedder-policy'] === 'require-corp' &&
        page.headers['cross-origin-resource-policy'] === 'same-origin' && page.headers['referrer-policy'] === 'no-referrer', page.headers);
  for (const [f, type] of [['html_web.js', 'text/javascript'], ['html_web.wasm', 'application/wasm'], ['html_web.data', 'application/octet-stream']]) {
    const r = await http(srv, `/${f}`);
    check(`${f}: 200 ${type}`, r.status === 200 && r.headers['content-type'].startsWith(type) && r.headers['cross-origin-embedder-policy'] === 'require-corp');
    const again = await http(srv, `/${f}`, { headers: { 'If-None-Match': r.headers.etag } });
    check(`${f}: 304 on a matching ETag`, again.status === 304);
  }
  const head = await http(srv, '/html_web.data', { method: 'HEAD' });
  check('HEAD has the length and no body', head.status === 200 && head.headers['content-length'] === '1000' && head.body === '');
  check('POST is 405', (await http(srv, '/html_web.js', { method: 'POST' })).status === 405);
  check('a test page under /pages/', (await http(srv, '/pages/basic/hello.html')).body === '<p>hello');
  // Path traversal, plain, encoded, double-encoded, backslashes, NUL, hidden files, absolute-form targets.
  const evil = ['/server.mjs', '/../outside.txt', '/pages/../outside.txt', '/pages/../app/server.mjs', '/pages/%2e%2e/outside.txt',
    '/pages/%2E%2E/outside.txt', '/pages/..%2foutside.txt', '/pages/..%2Foutside.txt', '/pages/%2e%2e%2foutside.txt', '/pages/..%5coutside.txt',
    '/pages/%252e%252e/outside.txt', '/pages/basic/hello.html%00.png', '/pages/basic/hello.html%00', '/html_web.js%00', '/pages/.hidden',
    '/pages/%2ehidden', '/pages/basic/../../outside.txt', '/pages/basic/%2e%2e/%2e%2e/outside.txt', '/pages//etc/passwd', '//etc/passwd',
    '/pages/..\\outside.txt', '/pages/basic/./hello.html', '/pages/%c0%ae%c0%ae/outside.txt', '/pages/', '/pages'];
  for (const p of evil) {
    const r = await http(srv, p, { raw: true });
    check(`traversal refused: ${p}`, r.status === 404 || r.status === 400, r.status);
    check(`traversal leaks nothing: ${p}`, !/outside|must never|secret|root:/.test(r.text));
  }
  for (const target of ['http://evil.example/html_web.js', '*', 'html_web.js']) {
    const r = await http(srv, target, { raw: true });
    check(`odd request target refused: ${target}`, r.status === 400 || r.status === 404, r.status);
  }
  // Host names: DNS rebinding sends the attacker's name.
  check('Host: another name is refused', (await http(srv, '/', { headers: { Host: `rebound.example:${srv.port}` } })).status === 403);
  check('Host: localhost is served', (await http(srv, '/html_web.js', { headers: { Host: `localhost:${srv.port}` } })).status === 200);
  check('Host: an IP literal is served', (await http(srv, '/html_web.js', { headers: { Host: `[::1]:${srv.port}` } })).status === 200);
  check('no Host is refused', (await http(srv, '/html_web.js', { raw: true, headers: { Host: '' } })).status >= 400);
  // A reverse proxy in front of a server not started for one (no --trust-proxy, no access key).
  for (const h of ['X-Forwarded-For', 'X-Real-IP', 'Forwarded']) {
    check(`a forwarded request (${h}) without --trust-proxy is refused`, (await http(srv, '/', { headers: { [h]: '203.0.113.9' } })).status === 403);
  }
}

async function testWebSocketAuth(srv) {
  const good = await ws(srv);
  check('WebSocket: right token, Origin and Host -> 101', good.status === 101 && /Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK\+xOo=/.test(good.handshake), good.handshake);
  good.sock.destroy();
  const t = srv.tokenForTests();
  const cases = {
    'wrong token': { path: `/?token=${'A'.repeat(t.length)}` }, 'token prefix': { path: `/?token=${t.slice(0, -1)}` }, 'no token': { path: '/' },
    'token on another path': { path: `/x?token=${t}` }, 'wrong Origin': { origin: 'http://evil.example' },
    'Origin of another port': { origin: `http://127.0.0.1:${srv.port + 1}` }, 'null Origin': { origin: 'null' }, 'no Origin': { origin: null },
    'wrong Host': { host: `rebound.example:${srv.port}`, origin: `http://rebound.example:${srv.port}` },
    'Origin host differs from Host': { origin: `http://localhost:${srv.port}` },
    'Origin without a port (port 80)': { origin: 'http://127.0.0.1' }, 'Origin https on this port': { origin: `https://127.0.0.1:${srv.port}` },
    'forwarded WebSocket without --trust-proxy': { extraHeaders: 'X-Forwarded-For: 203.0.113.9\r\n' },
  };
  for (const [name, o] of Object.entries(cases)) {
    const c = await ws(srv, o);
    check(`WebSocket refused: ${name}`, c.status >= 400 && c.status < 500, c.status);
    c.sock?.destroy();
  }
  // A client that resets its connection (a page closed abruptly) must not take the server down.
  const reset = await ws(srv);
  await P.socket(reset);
  reset.sock.resetAndDestroy();
  await sleep(200);
  const after = await ws(srv);
  check('a reset WebSocket leaves the server running', after.status === 101, after.status);
  after.sock.destroy();
  const v = await ws(srv, { extraHeaders: 'Sec-WebSocket-Version: 8\r\n' });
  check('WebSocket: a second, wrong version header is refused', v.status !== 101, v.status);
  v.sock?.destroy();
}

async function testFraming(srv) {
  // Fragmented call with a ping between the fragments; the reply comes after the last one.
  let c = await ws(srv);
  const msg = Buffer.alloc(20);
  msg.writeInt32LE(7, 0); msg.writeInt32LE(MSG.SOCKET, 4); msg.writeInt32LE(AF.INET, 8); msg.writeInt32LE(SOCK.STREAM, 12);
  c.replies.set(7, (b) => c.frames.push({ opcode: 'reply', payload: b }));
  c.send(0x2, msg.subarray(0, 5), { fin: false });
  c.send(0x9, Buffer.from('ping!'));
  c.send(0x0, msg.subarray(5, 12), { fin: false });
  c.send(0x0, msg.subarray(12), { fin: true });
  const pong = await c.nextFrame();
  check('ping between fragments gets a pong with its payload', pong && pong.opcode === 0xa && pong.payload.toString() === 'ping!', pong && pong.opcode);
  await sleep(100);
  const r = c.frames.find((f) => f.opcode === 'reply');
  if (r) c.frames.splice(c.frames.indexOf(r), 1);
  check('a fragmented message is reassembled', r && r.payload.readInt32LE(4) >= 64, r && r.payload.readInt32LE(4));
  // Close handshake: the server echoes the code.
  c.send(0x8, Buffer.from([0x03, 0xe8]));
  const close = await c.nextFrame();
  check('close is echoed', close && close.opcode === 0x8 && close.payload.readUInt16BE(0) === 1000);
  c.sock.destroy();

  const expectClose = async (name, frames, code) => {
    const k = await ws(srv);
    for (const f of frames) k.sock.write(f);
    let f;
    do { f = await k.nextFrame(); } while (f && f.opcode !== 0x8);
    check(`framing: ${name} closes with ${code}`, f && f.payload.readUInt16BE(0) === code, f && f.payload.readUInt16BE(0));
    k.sock.destroy();
  };
  const unmasked = Buffer.concat([Buffer.from([0x82, 0x04]), Buffer.from([1, 2, 3, 4])]);
  await expectClose('an unmasked frame', [unmasked], 1002);
  await expectClose('RSV bits', [encodeClientFrame(0x2, Buffer.alloc(8), { rsv: 0x40 })], 1002);
  await expectClose('an unknown opcode', [encodeClientFrame(0x3, Buffer.alloc(8))], 1002);
  await expectClose('a fragmented ping', [encodeClientFrame(0x9, Buffer.alloc(2), { fin: false })], 1002);
  await expectClose('a 126-byte ping', [encodeClientFrame(0x9, Buffer.alloc(126))], 1002);
  await expectClose('a continuation without a message', [encodeClientFrame(0x0, Buffer.alloc(8))], 1002);
  await expectClose('a new message inside a fragmented one', [encodeClientFrame(0x2, Buffer.alloc(8), { fin: false }), encodeClientFrame(0x2, Buffer.alloc(8))], 1002);
  await expectClose('invalid UTF-8 text', [encodeClientFrame(0x1, Buffer.from([0xc3, 0x28]))], 1007);
  await expectClose('a text message (the bridge is binary)', [encodeClientFrame(0x1, Buffer.from('hello'))], 1008);
  // Size limits (this server: 64 KB): the declared length alone closes it, nothing is buffered first.
  await expectClose('an oversize frame header', [encodeClientFrame(0x2, Buffer.alloc(0), { lengthOverride: 1 << 30 }).subarray(0, 14)], 1009);
  await expectClose('a 2^63 length', [Buffer.from([0x82, 0xff, 0x7f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 1, 2, 3, 4])], 1009);
  await expectClose('an oversize fragmented message', [encodeClientFrame(0x2, Buffer.alloc(40000), { fin: false }), encodeClientFrame(0x0, Buffer.alloc(40000))], 1009);
  const empty = encodeClientFrame(0x0, Buffer.alloc(0), { fin: false });
  await expectClose('a flood of empty continuation frames', [encodeClientFrame(0x2, Buffer.alloc(0), { fin: false }), Buffer.concat(Array(2000).fill(empty))], 1009);
  await expectClose('a bad close code', [encodeClientFrame(0x8, Buffer.from([0x03, 0xed]))], 1002);
}

async function testProxy(srv, echo) {
  const c = await ws(srv);
  check('proxy session opens', c.status === 101);
  // socket(): the client's musl constants, before any allow-list.
  const s1 = await P.socket(c, AF.INET, SOCK.STREAM | SOCK.CLOEXEC | SOCK.NONBLOCK);
  check('socket(AF_INET, SOCK_STREAM|SOCK_CLOEXEC|SOCK_NONBLOCK)', s1 && s1.ret >= 64, s1);
  for (const [name, args] of [['AF_INET6 SOCK_DGRAM', [AF.INET6, SOCK.DGRAM]], ['AF_UNIX', [1, SOCK.STREAM]], ['raw', [AF.INET, 3]],
                              ['macOS AF_INET6 number 30', [30, SOCK.STREAM]], ['UDP protocol', [AF.INET, SOCK.STREAM, 17]], ['AF_PACKET', [17, 3]]]) {
    const r = await P.socket(c, ...args);
    check(`socket refused: ${name}`, r && r.ret === -1 && r.errno === E.EACCES, r);
  }
  for (const [name, fn, size] of [['bind', MSG.BIND, 12], ['listen', MSG.LISTEN, 12], ['accept', MSG.ACCEPT, 16], ['socketpair', MSG.SOCKETPAIR, 20],
                                   ['sendto', MSG.SENDTO, 12], ['recvfrom', MSG.RECVFROM, 20], ['getnameinfo', MSG.GETNAMEINFO, 12], ['unknown 99', 99, 2064]]) {
    const r = await call(c, fn, [s1.ret, 0, 0, 0]);
    check(`call refused: ${name} (EACCES, a reply the client accepts)`, r && r.ret === -1 && r.errno === E.EACCES && r.size >= size, r && { ret: r.ret, errno: r.errno, size: r.size });
  }
  // connect, send, recv, names, options.
  const fd = s1.ret;
  check('recv before connect: ENOTCONN', (await P.recv(c, fd, 10)).errno === E.ENOTCONN);
  const conn = await P.connect(c, fd, '127.0.0.1', echo.port);
  check('connect to the echo server', conn && conn.ret === 0, conn);
  check('connect twice: EISCONN', (await P.connect(c, fd, '127.0.0.1', echo.port)).errno === E.EISCONN);
  check('setsockopt TCP_NODELAY', (await P.setsockopt(c, fd, 6, 1, 1)).ret === 0);
  const nd = await P.getsockopt(c, fd, 6, 1);
  check('getsockopt TCP_NODELAY (value after the header)', nd.ret === 0 && nd.size === 16 && nd.body.readInt32LE(0) === 1, nd);
  const soerr = await P.getsockopt(c, fd, 1, 4);
  check('getsockopt SO_ERROR = 0', soerr.ret === 0 && soerr.body.readInt32LE(0) === 0);
  check('getsockopt unknown: ENOPROTOOPT', (await P.getsockopt(c, fd, 1, 1234)).errno === E.ENOPROTOOPT);
  const peer = await P.name(c, fd, true);
  const pa = decodeSockaddr(peer.body.subarray(4));
  check('getpeername (musl sockaddr_in)', peer.ret === 0 && peer.body.readInt32LE(0) === 16 && pa.family === AF.INET && pa.address === '127.0.0.1' && pa.port === echo.port, pa);
  const local = decodeSockaddr((await P.name(c, fd, false)).body.subarray(4));
  check('getsockname', local.address === '127.0.0.1' && local.port > 0, local);
  check('send', (await P.send(c, fd, 'hello proxy')).ret === 11);
  await sleep(50);
  const peek = await P.recv(c, fd, 5, 0x2);
  check('recv MSG_PEEK', peek.ret === 5 && peek.body.toString() === 'hello');
  const got = await P.recv(c, fd, 100);
  check('recv', got.ret === 11 && got.body.toString() === 'hello proxy', got && got.body.toString());
  check('recv MSG_DONTWAIT with nothing: EAGAIN', (await P.recv(c, fd, 100, 0x40)).errno === E.EAGAIN);
  // A blocked recv does not hold up other calls; the data wakes it.
  const pendingRecv = P.recv(c, fd, 100, 0, 5000);
  const s2 = await P.socket(c);
  check('a call while a recv waits is answered at once', s2 && s2.ret > fd);
  await P.send(c, fd, 'late');
  const late = await pendingRecv;
  check('the waiting recv gets the later bytes', late && late.body.toString() === 'late');
  // shutdown(SHUT_RD) wakes a blocked recv with 0 (html_web cancels transfers so).
  echo.silent = true;
  const blocked = P.recv(c, fd, 100, 0, 5000);
  await sleep(50);
  check('shutdown(SHUT_RD)', (await P.shutdown(c, fd, 0)).ret === 0);
  const woke = await blocked;
  check('shutdown(SHUT_RD) wakes the recv with 0', woke && woke.ret === 0, woke);
  check('shutdown(SHUT_WR)', (await P.shutdown(c, fd, 1)).ret === 0);
  check('send after SHUT_WR: EPIPE', (await P.send(c, fd, 'x')).errno === E.EPIPE);
  check('shutdown(SHUT_RDWR) closes', (await P.shutdown(c, fd, 2)).ret === 0);
  check('the socket is gone: EBADF', (await P.send(c, fd, 'x')).errno === E.EBADF);
  echo.silent = false;
  // The peer closing: recv returns 0.
  const s3 = (await P.socket(c)).ret;
  await P.connect(c, s3, '127.0.0.1', echo.port);
  await P.shutdown(c, s3, 1);
  const eof = await P.recv(c, s3, 100);
  check('the peer ends: recv 0', eof && eof.ret === 0, eof);
  // Connection refused (a closed port).
  const closedPort = await new Promise((r) => { const t = createTcpServer(); t.listen(0, '127.0.0.1', () => { const p = t.address().port; t.close(() => r(p)); }); });
  const s4 = (await P.socket(c)).ret;
  const refused = await P.connect(c, s4, '127.0.0.1', closedPort);
  check('connect to a closed port: ECONNREFUSED', refused.ret === -1 && refused.errno === E.ECONNREFUSED, refused);
  // getaddrinfo: localhost resolves (names are not filtered; connect is), musl layout, the service port.
  const g = await P.getaddrinfo(c, 'localhost', '443', { socktype: SOCK.STREAM });
  const entries = g && g.ret === 0 ? gaiEntries(g) : [];
  check('getaddrinfo localhost', entries.length > 0 && entries.every((e) => e.port === 443 && e.socktype === SOCK.STREAM && e.protocol === 6 &&
        (e.address === '127.0.0.1' || e.address === '0:0:0:0:0:0:0:1')), entries);
  const g4 = await P.getaddrinfo(c, '93.184.215.14', 'https', { family: AF.INET, flags: 0x4 });
  check('getaddrinfo numeric host, service name', g4.ret === 0 && gaiEntries(g4)[0].address === '93.184.215.14' && gaiEntries(g4)[0].port === 443);
  const both = gaiEntries(await P.getaddrinfo(c, '8.8.8.8', '80'));
  check('getaddrinfo without a socket type: stream and datagram', both.length === 2 && both[0].socktype === 1 && both[1].socktype === 2);
  check('getaddrinfo AI_NUMERICHOST with a name: EAI_NONAME', (await P.getaddrinfo(c, 'localhost', '80', { flags: 0x4 })).ret === EAI.NONAME);
  check('getaddrinfo bad family: EAI_FAMILY', (await P.getaddrinfo(c, 'localhost', '80', { family: 30 })).ret === EAI.FAMILY);
  check('getaddrinfo bad service: EAI_SERVICE', (await P.getaddrinfo(c, 'localhost', 'gopher-x', {})).ret === EAI.SERVICE);
  check('getaddrinfo odd characters: EAI_NONAME', (await P.getaddrinfo(c, 'local host\n', '80', {})).ret === EAI.NONAME);
  check('getaddrinfo reply is the full struct', (await P.getaddrinfo(c, 'local host', '80', {})).size >= 2064);
  // Truncated messages get an error, not a crash.
  const short = await call(c, MSG.CONNECT, [s4]);
  check('a truncated call gets EINVAL', short && short.ret === -1 && short.errno === E.EINVAL);
  c.sock.destroy();
}

async function testEgressLive(srv) {
  const c = await ws(srv);
  // A name that resolves to loopback: getaddrinfo answers, connect refuses the address.
  const g = await P.getaddrinfo(c, 'localhost', '443', { socktype: SOCK.STREAM, family: AF.INET });
  const target = gaiEntries(g)[0];
  const fd = (await P.socket(c)).ret;
  const r = await P.connect(c, fd, target.address, target.port);
  check('egress: localhost (resolved to 127.0.0.1) is refused', r && r.ret === -1 && r.errno === E.EACCES, r);
  const ranges = ['10.0.0.1', '172.16.0.1', '192.168.1.1', '169.254.169.254', '100.64.0.1', '127.0.0.1', '0.0.0.0', '224.0.0.1', '255.255.255.255',
    '192.0.2.1', '198.18.0.1', '240.0.0.1'];
  for (const a of ranges) {
    const s = (await P.socket(c)).ret;
    const x = await P.connect(c, s, a, 443);
    check(`egress refuses ${a}:443`, x && x.errno === E.EACCES, x);
    await P.shutdown(c, s, 2);
  }
  for (const a of ['::1', '::', 'fe80::1', 'fc00::1', 'fd00::1', '::ffff:127.0.0.1', '::ffff:169.254.169.254', '64:ff9b::7f00:1', '2002:7f00:1::1', 'ff02::1', '::127.0.0.1']) {
    const s = (await P.socket(c, AF.INET6)).ret;
    const x = await P.connect(c, s, a, 443);
    check(`egress refuses [${a}]:443`, x && x.errno === E.EACCES, x);
    await P.shutdown(c, s, 2);
  }
  for (const port of [22, 25, 8080, 6379, 0, 65535]) {
    const s = (await P.socket(c)).ret;
    const x = await P.connect(c, s, '93.184.215.14', port);
    check(`egress refuses port ${port} of a public address`, x && x.errno === E.EACCES, x);
    await P.shutdown(c, s, 2);
  }
  const fam = (await P.socket(c, AF.INET)).ret;
  check('connect with the other family: EAFNOSUPPORT', (await P.connect(c, fam, '2606:4700::1111', 443)).errno === E.EAFNOSUPPORT);
  c.sock.destroy();
}

async function testLimits(srv, echo) {
  // Sockets per session (4 here).
  const c = await ws(srv);
  const fds = [];
  for (let i = 0; i < 4; ++i) fds.push((await P.socket(c)).ret);
  const fifth = await P.socket(c);
  check('sockets per session: the fifth gets EMFILE', fifth.ret === -1 && fifth.errno === E.EMFILE, fifth);
  await P.shutdown(c, fds[0], 2);
  const again = await P.socket(c);
  check('a closed socket frees its place (lowest number again)', again.ret === fds[0], again);
  // Sessions per address (2 here: this one and one more).
  const d = await ws(srv);
  const e = await ws(srv);
  check('sessions per address: the third is refused', d.status === 101 && e.status === 429, [d.status, e.status]);
  e.sock?.destroy();
  // At the limit, a session idle for longer than --session-evict-idle (1 s here) makes room; one with sockets does not.
  await sleep(1200);
  const f2 = await ws(srv);
  let dc;
  do { dc = await d.nextFrame(1000); } while (dc && dc.opcode !== 0x8);
  check('an idle session makes room for a new one (closed with 1001)', f2.status === 101 && dc && dc.payload.readUInt16BE(0) === 1001, [f2.status, dc && dc.opcode]);
  check('the session with sockets is kept', srv.sessionCount() === 2 && !c.closed, srv.sessionCount());
  d.sock.destroy(); f2.sock?.destroy();
  await sleep(100);
  // Idle timeout (1 s here): a connected socket whose peer stays silent.
  echo.silent = true;
  const fd = again.ret;
  await P.connect(c, fd, '127.0.0.1', echo.port);
  const t0 = Date.now();
  const idle = await P.recv(c, fd, 10, 0, 5000);
  check('idle timeout: a silent connection ends with ETIMEDOUT', idle && idle.ret === -1 && idle.errno === E.ETIMEDOUT && Date.now() - t0 < 4000, idle);
  echo.silent = false;
  for (const x of [fd, ...fds.slice(1)]) await P.shutdown(c, x, 2);
  await sleep(100);
  // Closing the WebSocket closes its sockets.
  const before = echo.conns.size;
  const s = (await P.socket(c)).ret;
  await P.connect(c, s, '127.0.0.1', echo.port);
  await sleep(50);
  const opened = echo.conns.size;
  c.sock.destroy();
  await sleep(300);
  check('closing the session closes its connections', opened > before && echo.conns.size < opened, [before, opened, echo.conns.size]);
  check('the session is gone', srv.sessionCount() === 0, srv.sessionCount());
  // Too many calls waiting (a hostile client queueing recvs): the session is closed (maxPending 512).
  const h = await ws(srv);
  const hs = (await P.socket(h)).ret;
  await P.connect(h, hs, '127.0.0.1', echo.port);
  echo.silent = true;
  for (let i = 0; i < 600; ++i) {
    const m = Buffer.alloc(20);
    m.writeInt32LE(50000 + i, 0); m.writeInt32LE(MSG.RECV, 4); m.writeInt32LE(hs, 8); m.writeInt32LE(10, 12);
    h.send(0x2, m);
  }
  let f;
  do { f = await h.nextFrame(); } while (f && f.opcode !== 0x8);
  check('too many waiting calls close the session (1008)', f && f.payload.readUInt16BE(0) === 1008, f && f.opcode);
  echo.silent = false;
  h.sock.destroy();
}

// The server's own buffers stay bounded when the peer or the client does not read.
async function testBackpressure(srv) {
  const { accounting, sessions } = srv.internalsForTests();
  const sessionOf = (n) => [...sessions][n];
  // A peer that accepts and never reads.
  const sink = createTcpServer((c) => { c.pause(); c.on('error', () => {}); sink.conns.add(c); });
  sink.conns = new Set();
  await new Promise((r) => sink.listen(0, '127.0.0.1', r));
  const c = await ws(srv);
  const fd = (await P.socket(c)).ret;
  await P.connect(c, fd, '127.0.0.1', sink.address().port);
  const chunk = Buffer.alloc(60000, 0x61);
  let answered = 0;
  for (let i = 0; i < 400; ++i) {  // 24 MB of sends, as fast as the client can write them
    call(c, MSG.SEND, [fd, chunk.length, 0], chunk, 30000).then((r) => { if (r) ++answered; });
  }
  await sleep(1500);
  const s = sessionOf(0);
  check('send to a peer that never reads: unsent bytes stay bounded', accounting.unsent < (4 << 20), accounting.unsent);
  check('send to a peer that never reads: the session stops reading calls', s && s.blocked && s.ws.holds.has('send') && answered < 200, [s?.blocked, answered]);
  for (const k of sink.conns) k.destroy();  // the peer goes away: the waiting sends fail, the session reads again
  const after = await P.socket(c, AF.INET, SOCK.STREAM, 0);
  check('the session reads calls again once the peer is gone', after && after.ret >= 64, after);
  check('the unsent bytes are released', accounting.unsent === 0, accounting.unsent);
  c.sock.destroy();
  sink.close();
  await sleep(100);

  // A client that sends pings and never reads the pongs.
  const p = await ws(srv);
  p.sock.pause();
  const ping = encodeClientFrame(0x9, Buffer.alloc(125, 1));
  const batch = Buffer.concat(Array(1000).fill(ping));
  for (let i = 0; i < 160; ++i) p.sock.write(batch);  // 21 MB of pings, 20 MB of pongs if all answered
  await sleep(1500);
  const ps = [...sessions].find((x) => x.ws.socket.remotePort === p.sock.localPort);
  check('pings from a client that never reads: the pongs waiting stay bounded', ps && ps.ws.bufferedAmount < (3 << 19), ps && ps.ws.bufferedAmount);
  check('pings from a client that never reads: the client stops being read', ps && ps.ws.holds.has('write'), ps && [...ps.ws.holds]);
  p.sock.resume();
  const r = await P.socket(p, AF.INET, SOCK.STREAM, 0, 20000);
  check('the client reads again: the session goes on', r && r.ret >= 64, r);
  p.sock.destroy();
  await sleep(100);
}

// Closed sockets: the connection goes (a peer that drips data and ignores the FIN cannot keep it), or lingers while its
// unsent bytes go out, counted in every limit, for at most lingerMs (1.5 s here). Limits: 4 per session, 8 per address.
async function testRelease(srv) {
  const { accounting } = srv.internalsForTests();
  const live = new Set();
  const drip = createTcpServer({ allowHalfOpen: true }, (c) => {
    live.add(c);
    if (drip.noRead) c.pause();
    const t = setInterval(() => c.write(Buffer.alloc(1024, 0x62)), 50);
    c.on('error', () => {});
    c.on('close', () => { clearInterval(t); live.delete(c); });
  });
  await new Promise((r) => drip.listen(0, '127.0.0.1', r));
  const port = drip.address().port;
  const c = await ws(srv);
  let opened = 0;
  for (let i = 0; i < 40; ++i) {
    const fd = (await P.socket(c)).ret;
    if (fd < 0) break;
    if ((await P.connect(c, fd, '127.0.0.1', port)).ret === 0) ++opened;
    await P.shutdown(c, fd, 2);
  }
  await sleep(500);
  check('closing a socket closes its connection (peer drips, ignores FIN)', opened === 40 && live.size === 0 && accounting.total === 0, [opened, live.size, accounting.total]);
  // A peer that never reads: each socket sends until about 512 KB wait in the server, then closes; they linger, counted.
  drip.noRead = true;
  const chunk = Buffer.alloc(128 << 10, 0x61);
  const fill = async (cl, fd) => {
    const base = accounting.unsent;
    for (let k = 0; k < 256 && accounting.unsent - base < (512 << 10); ++k) await call(cl, MSG.SEND, [fd, chunk.length, 0], chunk, 1000);
  };
  let refused = null, max = 0;
  const d = await ws(srv);
  const clients = [c, d];
  for (let i = 0; i < 12 && refused === null; ++i) {
    const cl = clients[i % 2];
    const s = await P.socket(cl);
    if (s.ret < 0) { refused = s.errno; break; }
    await P.connect(cl, s.ret, '127.0.0.1', port);
    await fill(cl, s.ret);
    await P.shutdown(cl, s.ret, 2);
    await sleep(50);
    max = Math.max(max, live.size);
  }
  check('lingering sockets count in the limits (EMFILE at the cap)', (refused === E.EMFILE || refused === E.ENFILE) && max <= 8, [refused, max]);
  check('lingering sockets: total and unsent are counted', accounting.total === live.size && accounting.total > 0 && accounting.unsent > 0, [accounting.total, live.size, accounting.unsent]);
  await sleep(2200);
  check('lingering sockets are destroyed after lingerMs, whatever the peer does', live.size === 0 && accounting.total === 0 && accounting.unsent === 0, [live.size, accounting.total, accounting.unsent]);
  // Closing a session ends its lingering sockets at once.
  const e = await ws(srv);
  const s = (await P.socket(e)).ret;
  await P.connect(e, s, '127.0.0.1', port);
  await fill(e, s);
  await P.shutdown(e, s, 2);
  await sleep(50);
  const lingered = live.size;
  e.sock.destroy();
  await sleep(300);
  check('closing the session ends its lingering sockets', lingered === 1 && live.size === 0 && accounting.total === 0 && accounting.unsent === 0, [lingered, live.size, accounting.total, accounting.unsent]);
  for (const x of clients) x.sock.destroy();
  for (const k of live) k.destroy();
  drip.close();
  await sleep(100);
}

// Connections at once per client address (4 here): more are dropped, other addresses are still served.
async function testConnectionLimit(srv) {
  const held = [];
  for (let i = 0; i < 4; ++i) {
    const k = connect({ host: '127.0.0.1', port: srv.port });
    await new Promise((r) => k.on('connect', r));
    k.write('GET /html_web.js HTTP/1.1\r\nHo');  // never finished
    k.on('error', () => {});
    k.on('data', () => {});
    held.push(k);
  }
  await sleep(100);
  const extra = await http(srv, '/html_web.js', { raw: true });
  check('connections per address: one more is dropped', extra.status === 0 || Number.isNaN(extra.status), extra.status);
  let v6 = null;
  try {
    v6 = await new Promise((res) => {
      const req = httpRequest({ host: '::1', port: srv.port, path: '/html_web.js', headers: { Host: `[::1]:${srv.port}` } }, (r) => { r.resume(); res(r.statusCode); });
      req.on('error', () => res(null));
      req.end();
    });
  } catch {}
  if (v6 !== null) check('connections per address: another address is served', v6 === 200, v6);
  else console.log('note: no IPv6 loopback; the other-address check was skipped');
  const t0 = Date.now();
  await new Promise((r) => held[0].on('close', r));
  check('a request whose headers never finish is closed promptly (headersTimeout)', Date.now() - t0 < 13000, Date.now() - t0);
  for (const k of held) k.destroy();
  await sleep(100);
  check('connections per address: served again once they close', (await http(srv, '/html_web.js')).status === 200);
}

async function testAccessKey(srv) {
  const key = 'correct horse battery staple';
  const page = await http(srv, '/html_web.js');
  check('access key: files need it (401 with the prompt)', page.status === 401 && /access key/.test(page.body));
  check('access key: / shows the prompt', (await http(srv, '/')).status === 401);
  const ws1 = await ws(srv);
  check('access key: a WebSocket without it is refused', ws1.status === 401, ws1.status);
  ws1.sock?.destroy();
  const form = (k, next = '/') => http(srv, '/__login', { method: 'POST', headers: { 'Content-Type': 'application/x-www-form-urlencoded' }, body: `key=${encodeURIComponent(k)}&next=${encodeURIComponent(next)}` });
  const wrong = await form('wrong key wrong key');
  check('access key: a wrong key is refused', wrong.status === 403 && !wrong.headers['set-cookie']);
  const right = await form(key, '//evil.example/');
  const cookie = String(right.headers['set-cookie'] || '').split(';')[0];
  check('access key: the right key sets an HttpOnly SameSite=Strict cookie', right.status === 303 && /HttpOnly/.test(right.headers['set-cookie']) &&
        /SameSite=Strict/.test(right.headers['set-cookie']) && !String(right.headers['set-cookie']).includes(key), right.headers['set-cookie']);
  check('access key: the next address stays on this server', right.headers.location === '/', right.headers.location);
  check('access key: with the cookie, files are served', (await http(srv, '/html_web.js', { headers: { Cookie: cookie } })).status === 200);
  check('access key: a forged cookie is refused', (await http(srv, '/html_web.js', { headers: { Cookie: 'cpp_html_access=forged' } })).status === 401);
  const ws2 = await ws(srv, { cookie });
  check('access key: a WebSocket with it and the token opens', ws2.status === 101, ws2.status);
  ws2.sock?.destroy();
  const r1 = await rws(srv);
  check('access key: the relay without it is refused', r1.status === 401, r1.status);
  r1.sock?.destroy();
  const r2 = await rws(srv, { cookie });
  check('access key: the relay with it and the token opens', r2.status === 101, r2.status);
  r2.sock?.destroy();
  for (let i = 0; i < 10; ++i) await form('another wrong key!');
  check('access key: guessing is rate limited', (await form(key)).status === 429);
}

// --- the relay (/relay) ---------------------------------------------------------------------------------------------------
const relayPath = (srv, token = srv.tokenForTests()) => `/relay?token=${token}`;
const rws = (srv, o = {}) => ws(srv, { path: relayPath(srv), ...o });
// The next relay message of stream `id` (of any stream when id is null) matching `type`, other messages kept in order.
async function relayNext(c, id, type, ms = 4000) {
  c.relayKept ??= [];
  const match = (m) => (id === null || m.id === id) && (!type || m.type === type);
  const i = c.relayKept.findIndex(match);
  if (i >= 0) return c.relayKept.splice(i, 1)[0];
  const until = Date.now() + ms;
  for (;;) {
    const f = await c.nextFrame(Math.max(1, until - Date.now()));
    if (!f) return null;
    if (f.opcode === 0x8) { c.relayKept.push({ type: 'close', code: f.payload.length >= 2 ? f.payload.readUInt16BE(0) : 1005 }); if (type === 'close') return c.relayKept.pop(); continue; }
    if (f.opcode !== 0x2) continue;
    const m = parseRelayReply(f.payload);
    if (match(m)) return m;
    c.relayKept.push(m);
  }
}
const relayClose = async (c, ms = 3000) => relayNext(c, null, 'close', ms);
// OPEN and wait for OPENED or END.
async function relayOpen(c, id, host, port, ms) {
  c.send(0x2, relayMessage.open(id, host, port));
  const until = Date.now() + (ms ?? 6000);
  for (;;) {
    const m = await relayNext(c, id, null, Math.max(1, until - Date.now()));
    if (!m || m.type === 'opened' || m.type === 'end') return m;
    c.relayKept.push(m);
  }
}

async function testRelayAuth(srv) {
  const good = await rws(srv);
  check('relay: right token, Origin and Host -> 101', good.status === 101, good.status);
  good.sock.destroy();
  const t = srv.tokenForTests();
  const cases = {
    'wrong token': { path: relayPath(srv, 'A'.repeat(t.length)) }, 'no token': { path: '/relay' }, 'token prefix': { path: relayPath(srv, t.slice(0, -1)) },
    'wrong Origin': { origin: 'http://evil.example' }, 'no Origin': { origin: null }, 'null Origin': { origin: 'null' },
    'Origin of another port': { origin: `http://127.0.0.1:${srv.port + 1}` },
    'wrong Host': { host: `rebound.example:${srv.port}`, origin: `http://rebound.example:${srv.port}` },
    'Origin host differs from Host': { origin: `http://localhost:${srv.port}` },
    'forwarded WebSocket without --trust-proxy': { extraHeaders: 'X-Forwarded-For: 203.0.113.9\r\n' },
    'another path': { path: `/relay/x?token=${t}` },
  };
  for (const [name, o] of Object.entries(cases)) {
    const c = await rws(srv, o);
    check(`relay refused: ${name}`, c.status >= 400 && c.status < 500, c.status);
    c.sock?.destroy();
  }
}

async function testRelay(srv, echo) {
  const { accounting } = srv.internalsForTests();
  const c = await rws(srv);
  check('relay session opens', c.status === 101);
  const before = echo.conns.size;
  const o = await relayOpen(c, 1, '127.0.0.1', echo.port);
  check('relay: OPEN an address -> OPENED with the address connected to', o && o.type === 'opened' && o.address === '127.0.0.1' && o.port === echo.port && o.family === 4, o);
  await sleep(50);
  check('relay: the server made the TCP connection', echo.conns.size === before + 1, [before, echo.conns.size]);
  c.send(0x2, relayMessage.data(1, Buffer.from('hello relay')));
  const ack = await relayNext(c, 1, 'ack');
  check('relay: DATA is acknowledged once written (ACK n)', ack && ack.n === 11, ack);
  const back = await relayNext(c, 1, 'data');
  check('relay: the peer\'s bytes come back as DATA', back && back.data.toString() === 'hello relay', back && back.data.toString());
  c.send(0x2, relayMessage.credit(1, 11));
  // A name: resolved by the server (localhost: --allow-private here).
  const n = await relayOpen(c, 2, 'localhost', echo.port);
  check('relay: OPEN a name -> resolved and connected by the server', n && n.type === 'opened' && (n.address === '127.0.0.1' || n.address === '::1'), n);
  const bad = await relayOpen(c, 3, 'no-such-host.invalid', 443);
  check('relay: an unknown name -> END with an EAI code (< 0)', bad && bad.type === 'end' && bad.code < 0, bad);
  const odd = await relayOpen(c, 4, 'a b/c', 443);
  check('relay: a name with other characters -> END EAI_NONAME, no lookup', odd && odd.type === 'end' && odd.code === EAI.NONAME, odd);
  const refused = await relayOpen(c, 5, '127.0.0.1', 1);
  check('relay: a refused connection -> END ECONNREFUSED', refused && refused.type === 'end' && refused.code === E.ECONNREFUSED, refused);
  for (const id of [3, 4, 5]) c.send(0x2, relayMessage.close(id));
  // A peer that answers and closes: its bytes, then END 0.
  const once = createTcpServer((k) => { k.on('error', () => {}); k.end('goodbye'); });
  await new Promise((r) => once.listen(0, '127.0.0.1', r));
  await relayOpen(c, 6, '127.0.0.1', once.address().port);
  const last = await relayNext(c, 6, 'data');
  const eof = await relayNext(c, 6, 'end');
  check('relay: the peer\'s last bytes, then END 0', last && last.data.toString() === 'goodbye' && eof && eof.code === 0, [last && last.data.toString(), eof]);
  c.send(0x2, relayMessage.close(6));
  once.close();
  // CLOSE closes the TCP connection.
  const open = echo.conns.size;
  c.send(0x2, relayMessage.close(1));
  await sleep(200);
  check('relay: CLOSE closes the TCP connection', echo.conns.size === open - 1, [open, echo.conns.size]);
  c.send(0x2, relayMessage.data(1, Buffer.from('after close')));  // ignored: no such stream
  await sleep(50);
  check('relay: DATA for a closed stream is ignored, the session stays', !c.closed);
  // Closing the WebSocket closes every connection of the session and releases its places.
  c.sock.destroy();
  await sleep(300);
  check('relay: a closed WebSocket closes its TCP connections', echo.conns.size === before, [before, echo.conns.size]);
  check('relay: and releases their places', accounting.total === 0, accounting.total);
  // Protocol violations close the session with 1008.
  for (const [name, frames] of [
    ['a reused stream id', [relayMessage.open(9, '127.0.0.1', echo.port), relayMessage.open(9, '127.0.0.1', echo.port)]],
    ['an unknown message type', [Buffer.from([77, 1, 0, 0, 0])]],
    ['a short message', [Buffer.from([1, 2])]],
  ]) {
    const k = await rws(srv);
    for (const f of frames) k.send(0x2, f);
    const cl = await relayClose(k);
    check(`relay: ${name} closes the session (1008)`, cl && cl.code === 1008, cl);
    k.sock.destroy();
  }
  const tx = await rws(srv);
  tx.send(0x1, Buffer.from('text'));
  const tc = await relayClose(tx);
  check('relay: a text message closes the session (1008)', tc && tc.code === 1008, tc);
  tx.sock.destroy();
  await sleep(100);
}

// The egress policy (default: ports 80 and 443 of public addresses) on the addresses the server resolved or was given.
async function testRelayEgress(srv) {
  const c = await rws(srv);
  let id = 100;
  const refusedOpen = async (host, port) => { const m = await relayOpen(c, ++id, host, port); c.send(0x2, relayMessage.close(id)); return m; };
  for (const port of [443, 80]) {
    const m = await refusedOpen('localhost', port);
    check(`relay egress: localhost:${port} (resolved to loopback by the server) -> EACCES`, m && m.type === 'end' && m.code === E.EACCES, m);
  }
  for (const a of ['10.0.0.1', '172.16.0.1', '192.168.1.1', '169.254.169.254', '100.64.0.1', '127.0.0.1', '127.1.2.3', '0.0.0.0', '224.0.0.1',
                   '255.255.255.255', '192.0.2.1', '198.18.0.1', '198.51.100.7', '203.0.113.5', '240.0.0.1', '192.0.0.8', '192.88.99.1']) {
    const m = await refusedOpen(a, 443);
    check(`relay egress refuses ${a}:443`, m && m.type === 'end' && m.code === E.EACCES, m);
  }
  for (const a of ['::1', '::', 'fe80::1', 'fc00::1', 'fd00::1', '::ffff:127.0.0.1', '::ffff:169.254.169.254', '64:ff9b::7f00:1', '2002:7f00:1::1',
                   'ff02::1', '::127.0.0.1', '2001:db8::1', '2001::1']) {
    const m = await refusedOpen(a, 443);
    check(`relay egress refuses [${a}]:443`, m && m.type === 'end' && m.code === E.EACCES, m);
  }
  for (const port of [22, 25, 8080, 6379, 0, 65535]) {
    const m = await refusedOpen('93.184.215.14', port);
    check(`relay egress refuses port ${port} of a public address`, m && m.type === 'end' && m.code === E.EACCES, m);
  }
  const s = [...srv.internalsForTests().sessions][0];
  check('relay egress: refusals are counted', s && s.stats.blocked >= 30, s && s.stats.blocked);
  c.sock.destroy();
  await sleep(100);
}

// Streams per session (4), per address (6) and in all (7); sessions per address (2, shared with the proxy); the idle
// timeout (1 s); oversize messages (64 KB).
async function testRelayLimits(srv, echo) {
  const { accounting } = srv.internalsForTests();
  const a = await rws(srv);
  for (let i = 1; i <= 4; ++i) await relayOpen(a, i, '127.0.0.1', echo.port);
  const fifth = await relayOpen(a, 5, '127.0.0.1', echo.port);
  check('relay: streams per session: the fifth -> END EMFILE', fifth && fifth.type === 'end' && fifth.code === E.EMFILE, fifth);
  a.send(0x2, relayMessage.close(1));
  await sleep(100);
  const again = await relayOpen(a, 6, '127.0.0.1', echo.port);
  check('relay: a closed stream frees its place', again && again.type === 'opened', again);
  const b = await rws(srv);
  check('relay: a second session from the address', b.status === 101, b.status);
  const third = await rws(srv);
  check('relay: sessions per address (shared with the proxy): the third is refused', third.status === 429, third.status);
  third.sock?.destroy();
  await relayOpen(b, 1, '127.0.0.1', echo.port);
  await relayOpen(b, 2, '127.0.0.1', echo.port);
  const perIp = await relayOpen(b, 3, '127.0.0.1', echo.port);
  check('relay: streams per address -> END EMFILE', perIp && perIp.type === 'end' && perIp.code === E.EMFILE && accounting.total === 6, [perIp, accounting.total]);
  // Idle timeout (1 s): a silent peer ends with ETIMEDOUT.
  echo.silent = true;
  b.send(0x2, relayMessage.close(3));
  b.send(0x2, relayMessage.close(2));
  await sleep(50);
  const idle = await relayOpen(b, 4, '127.0.0.1', echo.port);
  const t0 = Date.now();
  b.send(0x2, relayMessage.data(4, Buffer.from('x')));
  const end = await relayNext(b, 4, 'end', 5000);
  check('relay: idle timeout: a silent connection ends with END ETIMEDOUT', idle && idle.type === 'opened' && end && end.code === E.ETIMEDOUT && Date.now() - t0 < 4000, [idle, end]);
  echo.silent = false;
  // Oversize messages (--max-message 64 KB here): 1009.
  b.send(0x2, relayMessage.data(4, Buffer.alloc(70000)));
  const big = await relayClose(b);
  check('relay: an oversize message closes the session (1009)', big && big.code === 1009, big);
  b.sock.destroy();
  a.sock.destroy();
  await sleep(300);
  check('relay: every place released', accounting.total === 0 && srv.sessionCount() === 0, [accounting.total, srv.sessionCount()]);
}

// Flow control: the server sends at most WINDOW per stream before the client's credit; the upload window is enforced.
async function testRelayFlow(srv) {
  const flood = createTcpServer((k) => {
    k.on('error', () => {});
    const block = Buffer.alloc(1 << 16, 0x7a);
    const pump = () => { while (!k.destroyed && k.write(block)) { if ((k.sent = (k.sent || 0) + block.length) > (16 << 20)) return; } };
    k.on('drain', pump);
    pump();
  });
  await new Promise((r) => flood.listen(0, '127.0.0.1', r));
  const c = await rws(srv);
  c.sock.on('data', () => {});
  const o = await relayOpen(c, 1, '127.0.0.1', flood.address().port);
  let got = 0;
  const count = async (ms) => { for (let m; (m = await relayNext(c, 1, 'data', ms));) got += m.data.length; };
  await count(600);
  check('relay: without credit the server sends at most WINDOW (+ one read) per stream', o && o.type === 'opened' && got >= WINDOW && got <= WINDOW + (1 << 17), got);
  const first = got;
  c.send(0x2, relayMessage.credit(1, first));
  await count(600);
  check('relay: a credit lets more come', got > first && got <= 2 * WINDOW + (1 << 17), [first, got]);
  c.sock.destroy();
  // DATA larger than MAX_DATA (within the server's 4 MB message limit): a violation.
  const k = await rws(srv);
  await relayOpen(k, 1, '127.0.0.1', flood.address().port);
  k.send(0x2, relayMessage.data(1, Buffer.alloc(MAX_DATA + 1)));
  const cl = await relayClose(k);
  check('relay: DATA larger than MAX_DATA closes the session (1008)', cl && cl.code === 1008, cl);
  k.sock.destroy();
  flood.close();
  // The upload window, on a stream that never connects (its lookup never answers): more than WINDOW + MAX_DATA
  // unacknowledged is a violation.
  let why = null;
  const rs = new RelaySession(() => {}, { lookup: () => {}, onViolation: (w) => { why = w; } });
  rs.handle(relayMessage.open(1, 'example.com', 443));
  for (let i = 0; i < 6 && !why; ++i) rs.handle(relayMessage.data(1, Buffer.alloc(MAX_DATA)));
  check('relay: more than the upload window unacknowledged closes the session', why === 'relay upload window exceeded', why);
  rs.close();
  await sleep(100);
}

// DATA for a stream whose peer has closed (the stream stays until the client's CLOSE) reserves nothing: the server-wide
// unsent-byte budget comes back to 0, and another session can still upload.
async function testRelayAfterPeerClose(srv, echo) {
  const { accounting } = srv.internalsForTests();
  const closer = createTcpServer((k) => { k.on('error', () => {}); setTimeout(() => k.destroy(), 50); });
  await new Promise((r) => closer.listen(0, '127.0.0.1', r));
  const c = await rws(srv);
  c.sock.on('data', () => {});
  const ids = [1, 2, 3, 4];
  for (const id of ids) await relayOpen(c, id, '127.0.0.1', closer.address().port);
  const ends = [];
  for (const id of ids) ends.push(await relayNext(c, id, 'end', 3000));
  check('relay: a peer that closes -> END', ends.every((m) => m && m.type === 'end'), ends);
  await sleep(100);
  const before = accounting.unsent;
  for (let k = 0; k < 4; ++k) for (const id of ids) c.send(0x2, relayMessage.data(id, Buffer.alloc(60000, 0x61)));
  await sleep(200);
  check('relay: DATA after the peer closed reserves no unsent bytes', accounting.unsent === before && before === 0, [before, accounting.unsent]);
  check('relay: and the session stays', !c.closed);
  c.sock.destroy();
  await sleep(300);
  check('relay: unsent bytes back to 0 after the WebSocket closes', accounting.unsent === 0 && accounting.total === 0, [accounting.unsent, accounting.total]);
  const d = await rws(srv);
  await relayOpen(d, 1, '127.0.0.1', echo.port);
  d.send(0x2, relayMessage.data(1, Buffer.alloc(60000, 0x62)));
  const ack = await relayNext(d, 1, 'ack');
  check('relay: another session\'s upload is acknowledged afterwards', ack && ack.type === 'ack' && ack.n === 60000, ack);
  d.sock.destroy();
  closer.close();
  await sleep(200);
  check('relay: all released', accounting.unsent === 0 && accounting.total === 0, [accounting.unsent, accounting.total]);
}

// Name lookups at once, all sessions together (Accounting.maxLookups): getaddrinfo shares libuv's thread pool with file
// reads, and a timed-out lookup keeps its place until getaddrinfo returns.
async function testLookupCap() {
  const pending = [];
  let running = 0, most = 0;
  const lookup = (host, _o, cb) => { ++running; most = Math.max(most, running); pending.push(() => { --running; cb(null, [{ address: '192.0.2.1', family: 4 }]); }); };
  const accounting = new Accounting({ maxLookups: 2 });
  const policy = { check: () => 'refused for the test' };
  const ends = [];
  const sessions = [1, 2, 3].map(() => new RelaySession((b) => { const m = parseRelayReply(b); if (m.type === 'end') ends.push(m); },
                                                     { accounting, policy, lookup, lookupTimeoutMs: 100, maxLookups: 4 }));
  sessions.forEach((rs, i) => { for (let id = 1; id <= 3; ++id) rs.handle(relayMessage.open(id, `n${i}-${id}.example`, 443)); });
  check('lookups: at most maxLookups run at once across sessions', most === 2 && running === 2 && accounting.lookups === 2, [most, running, accounting.lookups]);
  await sleep(250);
  check('lookups: a timed-out lookup keeps its place until getaddrinfo returns', running === 2 && accounting.lookups === 2 && most === 2, [running, accounting.lookups]);
  check('lookups: lookups timed out while waiting answer EAI_AGAIN', ends.length === 9 && ends.every((m) => m.code === EAI.AGAIN), ends.length);
  for (const f of pending.splice(0)) f();
  check('lookups: the places are free again, nobody waits', accounting.lookups === 0 && accounting.lookupWaiting.length === 0 && running === 0,
        [accounting.lookups, accounting.lookupWaiting.length, running]);
  // Answers in time: every stream gets its lookup, two at once.
  const ends2 = [];
  const rs = new RelaySession((b) => { const m = parseRelayReply(b); if (m.type === 'end') ends2.push(m); }, { accounting, policy, lookup, maxLookups: 8 });
  most = 0;
  for (let id = 1; id <= 6; ++id) rs.handle(relayMessage.open(id, `m${id}.example`, 443));
  for (let k = 0; k < 6 && pending.length; ++k) pending.shift()();
  check('lookups: queued lookups all run, two at once', ends2.length === 6 && ends2.every((m) => m.code === E.EACCES) && most === 2 && accounting.lookups === 0,
        [ends2.length, most, accounting.lookups]);
  // The proxy shares the cap: its getaddrinfo waits for a place while the relay's lookups hold both.
  const replies = [];
  const ps = new ProxySession((b) => replies.push(b), { accounting, lookup, lookupTimeoutMs: 5000 });
  most = 0;
  rs.handle(relayMessage.open(7, 'r7.example', 443));
  rs.handle(relayMessage.open(8, 'r8.example', 443));
  const gai = Buffer.alloc(8 + 2048 + 128 + 20);
  gai.writeInt32LE(1, 0); gai.writeInt32LE(MSG.GETADDRINFO, 4); gai.write('p.example', 8); gai.write('443', 8 + 2048);
  ps.handle(gai);
  check('lookups: the proxy\'s getaddrinfo waits for a place too', running === 2 && accounting.lookupWaiting.length === 1, [running, accounting.lookupWaiting.length]);
  for (let k = 0; k < 3 && pending.length; ++k) pending.shift()();
  check('lookups: and then answers', replies.length === 1 && replies[0].readInt32LE(4) === 0 && most === 2 && accounting.lookups === 0,
        [replies.length, replies[0] && replies[0].readInt32LE(4), most, accounting.lookups]);
  for (const s of [...sessions, rs]) s.close();
  ps.close();
}

async function main() {
  const echo = await echoServer();
  const servers = [];
  try {
    testConfigPolicy();
    testRcvTimeout();
    await testEgressUnits();
    const plain = await start(['--pages', pagesDir, '--allow-private', '--allow-ports', 'all', '--max-message', '65536']);
    servers.push(plain);
    await testStatic(plain);
    await testWebSocketAuth(plain);
    await testFraming(plain);
    await testProxy(plain, echo);
    const strict = await start([]);
    servers.push(strict);
    await testEgressLive(strict);
    const small = await start(['--allow-private', '--allow-ports', 'all', '--max-sockets-per-session', '4', '--max-sessions-per-ip', '2', '--idle-timeout', '1',
                               '--session-evict-idle', '1']);
    servers.push(small);
    await testLimits(small, echo);
    const flow = await start(['--allow-private', '--allow-ports', 'all']);
    servers.push(flow);
    await testBackpressure(flow);
    const rel = await start(['--allow-private', '--allow-ports', 'all', '--max-sockets-per-session', '4', '--max-sockets-per-ip', '8'], { lingerMs: 1500 });
    servers.push(rel);
    await testRelease(rel);
    // The single-threaded build's relay.
    await testRelayAuth(plain);
    await testRelay(plain, echo);
    await testRelayEgress(strict);
    const relayLimits = await start(['--allow-private', '--allow-ports', 'all', '--max-sockets-per-session', '4', '--max-sockets-per-ip', '6',
                                     '--max-sessions-per-ip', '2', '--idle-timeout', '1', '--max-message', '65536']);
    servers.push(relayLimits);
    await testRelayLimits(relayLimits, echo);
    await testRelayFlow(flow);
    await testRelayAfterPeerClose(flow, echo);
    await testLookupCap();
    const conns = await start(['--host', '::', '--max-connections-per-ip', '4']).catch(() => start(['--max-connections-per-ip', '4']));
    servers.push(conns);
    await testConnectionLimit(conns);
    const keyed = await start([], { accessKey: 'correct horse battery staple' });
    servers.push(keyed);
    await testAccessKey(keyed);
    // HTTPS: the same port serves wss.
    let openssl = true;
    try {
      execFileSync('openssl', ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-days', '1', '-subj', '/CN=localhost', '-keyout', join(tmp, 'key.pem'),
                               '-out', join(tmp, 'cert.pem')], { stdio: 'ignore' });
    } catch { openssl = false; }
    if (openssl) {
      const secure = await start(['--cert', join(tmp, 'cert.pem'), '--key', join(tmp, 'key.pem')]);
      secure.tls = true;
      servers.push(secure);
      const r = await http(secure, '/html_web.wasm');
      check('https: files', r.status === 200 && r.headers['content-type'] === 'application/wasm');
      const w = await ws(secure);
      check('https: wss on the same port', w.status === 101, w.status);
      const so = w.status === 101 ? await P.socket(w) : null;
      check('https: proxy calls over wss', so && so.ret >= 64);
      w.sock?.destroy();
      const ow = await ws(secure, { origin: `http://127.0.0.1:${secure.port}` });
      check('https: an http:// Origin of the same host and port is refused', ow.status === 403, ow.status);
      ow.sock?.destroy();
    } else {
      console.log('note: openssl not found; HTTPS not tested');
    }
    check('no token in the log', !quietLog.some((l) => servers.some((s) => l.includes(s.tokenForTests()))));
    check('no access key in the log', !quietLog.some((l) => l.includes('correct horse')));
  } catch (e) {
    ++failures;
    console.log(`FAIL exception: ${e.stack || e}`);
  } finally {
    for (const s of servers) await s.close().catch(() => {});
    echo.close();
    for (const c of echo.conns) c.destroy();
    rmSync(tmp, { recursive: true, force: true });
  }
  console.log(`test_server: ${checks - failures}/${checks} checks passed${failures ? ` (${failures} FAILED)` : ''}`);
  process.exit(failures ? 1 : 0);
}

main();
