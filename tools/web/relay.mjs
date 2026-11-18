// relay.mjs: the TCP relay of html_web's single-threaded build (tools/web/server.mjs, WebSocket path /relay;
// docs/design/browser.md section 8.1).
//
// The threaded html_web reaches the network through Emscripten's websocket_to_posix_proxy protocol (socket_proxy.mjs),
// whose client blocks a pthread per call. The single-threaded build (html_web_st, for pages that are not cross-origin
// isolated, such as plain HTTP from another machine) has no threads to block: libcurl runs non-blocking on the page's
// main thread, and each of its TCP connections is a stream of this relay, multiplexed over one WebSocket per page.
//
// Messages are binary: one byte of type, the stream id (uint32 little-endian), then the type's fields.
//   client -> server  OPEN    1 id port(u16) host(UTF-8, the rest): resolve host here, connect (egress policy applies)
//                     DATA    2 id bytes: to the peer (at most MAX_DATA per message; at most WINDOW not yet acknowledged)
//                     CLOSE   3 id: the client closed the stream; the connection is closed (after unsent bytes, LINGER_MS)
//                     CREDIT  4 id n(u32): the client consumed n more bytes of what was sent to it
//   server -> client  OPENED  1 id family(u8 4|6) port(u16) address(4 or 16 bytes): connected to that address
//                     DATA    2 id bytes: from the peer (at most WINDOW not yet credited per stream)
//                     END     3 id code(i32): 0 the peer finished sending; > 0 an errno (musl numbering: ECONNREFUSED,
//                             EACCES for the egress policy, ETIMEDOUT, ...); < 0 an EAI_* code (the name did not resolve)
//                     ACK     4 id n(u32): n more bytes the client sent were written to the peer
// Flow control is credit based in both directions, so neither side buffers more than WINDOW per stream and one slow
// stream never holds up the others. The server also stops reading from peers while the WebSocket to the client has more
// than its high-water mark queued (writable()), and resumes on flush().
//
// Security (the same as the proxy's; server.mjs checks the token, Origin, Host and access key before a session starts):
// names are resolved here with the server's resolver and the egress policy (egress.mjs) is applied to every address the
// name resolved to, before connecting to an allowed one as a literal (net never resolves anything itself), so DNS
// rebinding cannot reach a refused address; limits per session (streams), per client address and in all (Accounting,
// shared with the proxy), connect and idle timeouts, lookups at once per session and in all, unsent bytes in all; a
// closed WebSocket closes every connection of its session. Protocol violations (unknown types, a reused id, too much unacknowledged data,
// oversize messages) close the session (onViolation).
import { lookup } from 'node:dns';
import { isIPv4, isIPv6 } from 'node:net';
import { E, EAI, connectLiteral, errnoOf, lookupErrorCode, lookupableName } from './socket_proxy.mjs';
import { formatIPv6, parseIPv6 } from './egress.mjs';

export const RELAY = { OPEN: 1, DATA: 2, CLOSE: 3, CREDIT: 4 };          // client -> server
export const RELAY_REPLY = { OPENED: 1, DATA: 2, END: 3, ACK: 4 };       // server -> client
export const WINDOW = 1 << 20;     // bytes in flight per stream and direction
export const MAX_DATA = 1 << 18;   // bytes in one DATA message from the client
const CHUNK = 1 << 16;             // bytes in one DATA message to the client
const LINGER_MS = 10000;           // a closed stream's unsent bytes get this long (absolute) to go out

const header = (type, id, extra = 0) => {
  const b = Buffer.alloc(5 + extra);
  b[0] = type;
  b.writeUInt32LE(id >>> 0, 1);
  return b;
};

// One WebSocket's relayed streams. `send(buffer)` writes a message to the client. Options: policy (EgressPolicy),
// accounting (Accounting), clientIp, maxSockets (streams per session), connectTimeoutMs (lookup and connect),
// idleTimeoutMs, lookupTimeoutMs, maxLookups (at once; more wait), lingerMs, log(level, text), onViolation(reason),
// writable() (false while the WebSocket to the client is backed up), lookup (dns.lookup, for tests).
export class RelaySession {
  constructor(send, opts) {
    this.out = send;
    this.o = { maxSockets: 64, connectTimeoutMs: 30000, idleTimeoutMs: 300000, lookupTimeoutMs: 10000, maxLookups: 16,
               log: () => {}, onViolation: () => {}, lookup, ...opts };
    this.streams = new Map();
    this.lingering = new Set();  // closed by the client, unsent bytes still going out: counted in every limit until gone
    this.lookups = 0;
    this.lookupQueue = [];
    this.lastCall = Date.now();
    this.closed = false;
    this.stats = { calls: 0, sockets: 0, connects: 0, blocked: 0, bytesUp: 0, bytesDown: 0 };
  }

  send(buf) { if (!this.closed) this.out(buf); }
  writable() { return !this.o.writable || this.o.writable(); }
  violation(why) { if (!this.closed) this.o.onViolation(why); }

  // No streams: closing the session loses nothing (servers evict these at a session limit).
  idleFor(now = Date.now()) { return this.streams.size === 0 && this.lingering.size === 0 ? now - this.lastCall : 0; }

  handle(buf) {
    if (this.closed) return;
    if (buf.length < 5) return this.violation('short relay message');
    ++this.stats.calls;
    this.lastCall = Date.now();
    const type = buf[0], id = buf.readUInt32LE(1);
    switch (type) {
      case RELAY.OPEN: return this.open(id, buf);
      case RELAY.DATA: return this.data(id, buf.subarray(5));
      case RELAY.CLOSE: { const s = this.streams.get(id); if (s) this.release(s); return; }
      case RELAY.CREDIT: {
        if (buf.length < 9) return this.violation('short credit');
        const s = this.streams.get(id);
        if (!s) return;
        s.inFlight = Math.max(0, s.inFlight - buf.readUInt32LE(5));
        return this.adjust(s);
      }
      default: return this.violation(`unknown relay message ${type}`);
    }
  }

  // --- open: resolve, check, connect ----------------------------------------------------------------------------------
  open(id, buf) {
    if (this.streams.has(id)) return this.violation('stream id in use');
    if (buf.length < 8) return this.violation('short open');
    const port = buf.readUInt16LE(5), host = buf.toString('utf8', 7);
    const end = (code) => this.send(this.endMessage(id, code));
    if (this.streams.size + this.lingering.size >= this.o.maxSockets) return end(E.EMFILE);
    const err = this.o.accounting ? this.o.accounting.acquire(this.o.clientIp) : 0;
    if (err) return end(err);
    const s = { id, host, port, state: 'resolving', sock: null, ended: false, inFlight: 0, unacked: 0, unsent: 0, early: [],
                timer: null, counted: true };
    this.streams.set(id, s);
    ++this.stats.sockets;
    s.timer = setTimeout(() => this.fail(s, E.ETIMEDOUT), this.o.connectTimeoutMs);
    s.timer.unref?.();
    const literal = isIPv4(host) ? 4 : isIPv6(host) ? 6 : 0;
    if (literal) return this.connectTo(s, [{ address: host, family: literal }]);
    if (!lookupableName(host)) return this.fail(s, EAI.NONAME);
    this.lookupQueue.push(s);
    this.nextLookup();
  }

  nextLookup() {
    while (!this.closed && this.lookups < this.o.maxLookups && this.lookupQueue.length) {
      const s = this.lookupQueue.shift();
      if (s.state !== 'resolving') continue;
      ++this.lookups;
      let finished = false;
      const finish = (fn) => {
        if (finished) return;
        finished = true;
        clearTimeout(timer);
        --this.lookups;
        if (!this.closed && s.state === 'resolving') fn();
        this.nextLookup();
      };
      const timer = setTimeout(() => finish(() => this.fail(s, EAI.AGAIN)), this.o.lookupTimeoutMs);
      timer.unref?.();
      // A place among the server's lookups (Accounting.lookupSlot): getaddrinfo shares libuv's thread pool with file reads.
      const run = () => {
        if (finished || this.closed || s.state !== 'resolving') { finish(() => {}); return false; }
        this.o.lookup(s.host, { all: true, family: 0, order: 'verbatim' }, (e, addresses) => {
          this.o.accounting?.lookupDone();
          finish(() => {
            if (e) return this.fail(s, lookupErrorCode(e));
            this.connectTo(s, addresses);
          });
        });
        return true;
      };
      if (this.o.accounting) this.o.accounting.lookupSlot(run); else run();
    }
  }

  // Connects to the first address the egress policy allows (IPv4 before IPv6), trying the next one when it fails.
  connectTo(s, addresses) {
    const allowed = [];
    for (const a of [...addresses].sort((x, y) => x.family - y.family)) {
      const why = this.o.policy ? this.o.policy.check(a.address, s.port) : null;
      if (why) {
        ++this.stats.blocked;
        this.o.log('info', `egress: refused ${s.host === a.address ? '' : `${s.host} -> `}${a.family === 6 ? `[${a.address}]` : a.address}:${s.port}: ${why}`);
      } else allowed.push(a);
    }
    if (!allowed.length) return this.fail(s, E.EACCES);
    s.state = 'connecting';
    const attempt = (i) => {
      if (s.state !== 'connecting') return;
      const a = allowed[i];
      ++this.stats.connects;
      const sock = connectLiteral(a.address, s.port, a.family);
      s.sock = sock;
      sock.once('connect', () => this.connected(s, a));
      sock.on('error', (e) => {
        if (s.state === 'connecting' && s.sock === sock) {
          sock.destroy();
          if (i + 1 < allowed.length) return attempt(i + 1);
          return this.fail(s, errnoOf(e));
        }
        if (s.state === 'open') this.endStream(s, errnoOf(e));
      });
    };
    attempt(0);
  }

  connected(s, a) {
    if (s.state !== 'connecting') return;
    clearTimeout(s.timer);
    s.state = 'open';
    const sock = s.sock;
    sock.setNoDelay(true);
    if (this.o.idleTimeoutMs > 0) sock.setTimeout(this.o.idleTimeoutMs, () => { this.endStream(s, E.ETIMEDOUT); sock.destroy(); });
    const bytes = a.family === 6 ? parseIPv6(a.address) : Buffer.from(a.address.split('.').map(Number));
    const m = header(RELAY_REPLY.OPENED, s.id, 3 + bytes.length);
    m[5] = a.family;
    m.writeUInt16LE(s.port, 6);
    bytes.copy(m, 8);
    this.send(m);
    sock.on('data', (d) => this.fromPeer(s, d));
    sock.on('end', () => this.endStream(s, 0));
    sock.on('close', () => { this.endStream(s, E.ECONNRESET); this.settle(s); });
    for (const b of s.early.splice(0)) this.write(s, b);
    this.adjust(s);
  }

  // A stream that never connected: END with the code, the stream stays (counted) until the client closes it.
  fail(s, code) {
    if (s.state === 'failed' || s.state === 'closed') return;
    clearTimeout(s.timer);
    s.state = 'failed';
    s.sock?.destroy();
    this.releaseEarly(s);
    if (code === E.EACCES || code < 0) this.o.log('debug', `relay: ${s.host}:${s.port}: ${code}`);
    this.send(this.endMessage(s.id, code));
    s.ended = true;
  }

  endMessage(id, code) {
    const m = header(RELAY_REPLY.END, id, 4);
    m.writeInt32LE(code | 0, 5);
    return m;
  }

  endStream(s, code) {
    if (s.ended || this.streams.get(s.id) !== s) return;
    s.ended = true;
    this.send(this.endMessage(s.id, code));
  }

  // --- data ------------------------------------------------------------------------------------------------------------
  data(id, payload) {
    if (payload.length > MAX_DATA) return this.violation('relay data message too large');
    const s = this.streams.get(id);
    // The connection is gone or no longer writable (the client learns from END): nothing is reserved for these bytes,
    // since settle() has already released the stream's unsent bytes and no write callback would release them again.
    if (!s || s.state === 'failed' || s.settled || s.ended && !s.sock ||
        (s.sock && (s.sock.destroyed || s.sock.writableEnded))) return;
    s.unacked += payload.length;
    if (s.unacked > WINDOW + MAX_DATA) return this.violation('relay upload window exceeded');
    if (!payload.length) return;
    if (this.o.accounting && !this.o.accounting.reserveUnsent(payload.length)) {
      s.unacked -= payload.length;
      return this.endStream(s, E.ENOBUFS);
    }
    s.unsent += payload.length;
    this.stats.bytesUp += payload.length;
    const b = Buffer.from(payload);  // the WebSocket's buffer is reused for the next message
    if (s.state === 'open') this.write(s, b);
    else s.early.push(b);
  }

  // Every byte reserved in data() is released exactly once: by this callback, or by settle() (which takes all of
  // s.unsent, including writes still pending) when the connection goes first. data() reserves nothing once settled.
  write(s, b) {
    if (s.sock.destroyed) { s.unsent -= b.length; this.o.accounting?.releaseUnsent(b.length); return; }
    s.sock.write(b, () => {
      if (s.settled) return;  // settle() released these bytes with the rest of s.unsent
      s.unsent -= b.length;
      this.o.accounting?.releaseUnsent(b.length);
      if (this.streams.get(s.id) !== s) return;  // closed (its id may be in use again)
      s.unacked -= b.length;
      const m = header(RELAY_REPLY.ACK, s.id, 4);
      m.writeUInt32LE(b.length, 5);
      this.send(m);
    });
  }

  releaseEarly(s) {
    for (const b of s.early.splice(0)) { s.unsent -= b.length; this.o.accounting?.releaseUnsent(b.length); }
  }

  fromPeer(s, d) {
    if (this.streams.get(s.id) !== s) return;
    this.stats.bytesDown += d.length;
    for (let at = 0; at < d.length; at += CHUNK) {
      const part = d.subarray(at, Math.min(d.length, at + CHUNK));
      const m = header(RELAY_REPLY.DATA, s.id, part.length);
      part.copy(m, 5);
      this.send(m);
    }
    s.inFlight += d.length;
    this.adjust(s);
  }

  // Reads from the peer while less than WINDOW waits for the client's credit and the WebSocket is not backed up.
  adjust(s) {
    const sock = s.sock;
    if (!sock || sock.destroyed || s.state !== 'open') return;
    if (s.inFlight >= WINDOW || !this.writable()) { if (!sock.isPaused()) sock.pause(); }
    else if (sock.isPaused()) sock.resume();
  }

  // The WebSocket drained: read from the peers again.
  flush() {
    for (const s of this.streams.values()) this.adjust(s);
  }

  // --- close ------------------------------------------------------------------------------------------------------------
  // The connection's bytes no longer count (it is gone, or its stream left the session).
  settle(s) {
    if (s.settled) return;
    s.settled = true;
    this.o.accounting?.releaseUnsent(s.unsent);
    s.unsent = 0;
  }

  // The stream leaves the session: its connection is closed. Unsent bytes get LINGER_MS to go out (the stream is still
  // counted in every socket limit until then).
  release(s, { graceful = true } = {}) {
    if (this.streams.get(s.id) !== s) return;
    this.streams.delete(s.id);
    clearTimeout(s.timer);
    const wasResolving = s.state === 'resolving';
    s.state = 'closed';
    this.releaseEarly(s);
    let freed = false;
    const free = () => {
      if (freed) return;
      freed = true;
      this.lingering.delete(s);
      this.settle(s);
      this.o.accounting?.release(this.o.clientIp);
    };
    const sock = s.sock;
    if (sock) { sock.removeAllListeners('data'); sock.on('error', () => {}); }
    if (sock && !sock.destroyed && graceful && !this.closed && s.unsent > 0 && !sock.writableFinished) {
      this.lingering.add(s);
      sock.pause();
      const timer = setTimeout(() => sock.destroy(), this.o.lingerMs ?? LINGER_MS);
      timer.unref?.();
      sock.once('close', () => { clearTimeout(timer); free(); });
      sock.once('finish', () => sock.destroy());
      sock.end();
      return;
    }
    sock?.destroy();
    free();
    if (wasResolving) this.nextLookup();
  }

  close() {
    if (this.closed) return;
    this.closed = true;
    for (const s of [...this.streams.values()]) this.release(s, { graceful: false });
    for (const s of this.lingering) s.sock.destroy();  // their 'close' frees them
    this.lookupQueue = [];
  }
}

// --- the client side, for tests (tools/web/test_server.mjs) -------------------------------------------------------------
export const relayMessage = {
  open: (id, host, port) => { const h = Buffer.from(host, 'utf8'), m = header(RELAY.OPEN, id, 2 + h.length); m.writeUInt16LE(port, 5); h.copy(m, 7); return m; },
  data: (id, bytes) => { const m = header(RELAY.DATA, id, bytes.length); Buffer.from(bytes).copy(m, 5); return m; },
  close: (id) => header(RELAY.CLOSE, id),
  credit: (id, n) => { const m = header(RELAY.CREDIT, id, 4); m.writeUInt32LE(n, 5); return m; },
};

// {type, id, ...} of a server message.
export function parseRelayReply(buf) {
  const type = buf[0], id = buf.readUInt32LE(1);
  switch (type) {
    case RELAY_REPLY.OPENED: {
      const family = buf[5], port = buf.readUInt16LE(6), bytes = buf.subarray(8);
      return { type: 'opened', id, family, port, address: family === 6 ? formatIPv6(bytes) : [...bytes].join('.') };
    }
    case RELAY_REPLY.DATA: return { type: 'data', id, data: buf.subarray(5) };
    case RELAY_REPLY.END: return { type: 'end', id, code: buf.readInt32LE(5) };
    case RELAY_REPLY.ACK: return { type: 'ack', id, n: buf.readUInt32LE(5) };
    default: return { type: 'unknown', id };
  }
}
