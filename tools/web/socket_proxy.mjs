// socket_proxy.mjs: Emscripten 6.0.13's websocket_to_posix_proxy protocol in Node (tools/web/server.mjs; the reference
// is <emscripten>/tools/websocket_to_posix_proxy/src/websocket_to_posix_proxy.c and the bridge client
// system/lib/websocket/websocket_to_posix_socket.c).
//
// The client (html_web, -sPROXY_POSIX_SOCKETS) turns each POSIX socket call into one binary WebSocket message
// {int callId; int function; ...arguments} in its own ABI (wasm32 musl: little-endian 32-bit ints, Linux numbering of
// families, flags, options and errno, sockaddr with a 16-bit family first) and blocks the calling pthread until a reply
// {int callId; int ret; int errno; ...results} with that callId arrives. A reply shorter than the client expects is
// dropped by the client and its thread waits forever, so every reply here, errors included, is at least as long as
// the client's result struct for that call.
//
// Threading model, kept: the C proxy runs recv, connect and accept on a thread each (they block) and every other call
// synchronously in the WebSocket's reader thread, in arrival order. Here every call is answered from Node's event loop:
// the non-blocking ones at once and in arrival order, connect when the connection is made or fails, recv when bytes,
// end of stream or an error arrive (recvs on one socket in order), getaddrinfo when the lookup ends, and send at once
// unless more than SEND_HIGH_WATER bytes wait for the peer (then when they drained, as a blocking send would). Each
// calling thread waits only for its own callId, so replies to calls from different threads may come in any order, as
// with the C proxy. A blocking send in the C proxy stops its session from reading further calls; here, while a send
// waits (or more than SESSION_UNSENT_MAX bytes of the session wait for their peers), the session asks its WebSocket to
// stop reading (the `flow(blocked)` option) and resumes it when they drained or failed. Bytes received from peers and
// not yet recv'd are bounded per socket (READ_HIGH_WATER) and per session (SESSION_READ_MAX): past them the peers are
// not read. Unsent bytes of all sessions together are bounded by Accounting's maxUnsent (a send past it: ENOBUFS).
//
// What is served (outgoing TCP only, as the patched C proxy did): socket (AF_INET/AF_INET6 x SOCK_STREAM), connect
// (through the egress policy, egress.mjs, on the address itself), send, recv (MSG_PEEK, MSG_DONTWAIT, MSG_WAITALL),
// shutdown (SHUT_RDWR also closes, like the C proxy patch), getsockname, getpeername, getsockopt / setsockopt (the
// options below), getaddrinfo (the server's resolver, dns.lookup; results are not filtered: connect is). Refused with
// EACCES: socketpair, bind, listen, accept, sendto, recvfrom, sendmsg, recvmsg, getnameinfo and anything unknown.
// Differences from the C proxy, all deliberate: socket numbers are this session's own (from FD_BASE, the lowest free),
// not the server's descriptors; a shutdown during a connect aborts the connect (ECONNABORTED) instead of letting it run
// to its 30 s timeout; getsockopt's reply carries the value right after the header, where the bridge client reads it
// (the C proxy puts an option_len field there, which the client then reads as the value).
import { lookup } from 'node:dns';
import { isIPv4, isIPv6, Socket } from 'node:net';
import { formatIPv6, parseIPv6 } from './egress.mjs';

export const MSG = {
  SOCKET: 1, SOCKETPAIR: 2, SHUTDOWN: 3, BIND: 4, CONNECT: 5, LISTEN: 6, ACCEPT: 7, GETSOCKNAME: 8, GETPEERNAME: 9, SEND: 10,
  RECV: 11, SENDTO: 12, RECVFROM: 13, SENDMSG: 14, RECVMSG: 15, GETSOCKOPT: 16, SETSOCKOPT: 17, GETADDRINFO: 18, GETNAMEINFO: 19,
};

// The client's (musl) numbering.
export const AF = { UNSPEC: 0, INET: 2, INET6: 10 };
export const SOCK = { STREAM: 1, DGRAM: 2, NONBLOCK: 0o4000, CLOEXEC: 0o2000000 };
export const E = {
  EPERM: 1, ENOENT: 2, EINTR: 4, EIO: 5, EBADF: 9, EAGAIN: 11, ENOMEM: 12, EACCES: 13, EFAULT: 14, EINVAL: 22, ENFILE: 23,
  EMFILE: 24, EPIPE: 32, ENOTSOCK: 88, EDESTADDRREQ: 89, EMSGSIZE: 90, EPROTOTYPE: 91, ENOPROTOOPT: 92, EPROTONOSUPPORT: 93,
  EOPNOTSUPP: 95, EAFNOSUPPORT: 97, EADDRINUSE: 98, EADDRNOTAVAIL: 99, ENETDOWN: 100, ENETUNREACH: 101, ENETRESET: 102,
  ECONNABORTED: 103, ECONNRESET: 104, ENOBUFS: 105, EISCONN: 106, ENOTCONN: 107, ESHUTDOWN: 108, ETIMEDOUT: 110,
  ECONNREFUSED: 111, EHOSTDOWN: 112, EHOSTUNREACH: 113, EALREADY: 114, EINPROGRESS: 115,
};
export const EAI = { BADFLAGS: -1, NONAME: -2, AGAIN: -3, FAIL: -4, NODATA: -5, FAMILY: -6, SOCKTYPE: -7, SERVICE: -8, MEMORY: -10, SYSTEM: -11 };
const AI = { PASSIVE: 0x1, CANONNAME: 0x2, NUMERICHOST: 0x4, V4MAPPED: 0x8, ALL: 0x10, ADDRCONFIG: 0x20, NUMERICSERV: 0x400 };
const MSGF = { OOB: 0x1, PEEK: 0x2, DONTWAIT: 0x40, WAITALL: 0x100, NOSIGNAL: 0x4000 };
const SOL_SOCKET = 1, IPPROTO_TCP = 6;
const SO = { REUSEADDR: 2, TYPE: 3, ERROR: 4, SNDBUF: 7, RCVBUF: 8, KEEPALIVE: 9, LINGER: 13, REUSEPORT: 15, RCVTIMEO: 20, SNDTIMEO: 21, ACCEPTCONN: 30, PROTOCOL: 38, DOMAIN: 39 };
const TCP = { NODELAY: 1, MAXSEG: 2, KEEPIDLE: 4, KEEPINTVL: 5, KEEPCNT: 6 };

const MAX_NODE_LEN = 2048, MAX_SERVICE_LEN = 128;
const RESULT_HEADER = 12;           // callId, ret, errno
const GAI_RESULT = RESULT_HEADER + MAX_NODE_LEN + 4;  // + ai_canonname[2048] + addrCount
const MAX_RECV = 1 << 20;           // bytes one recv may return (the C proxy patch's cap)
const READ_HIGH_WATER = 1 << 20;    // received bytes held per socket before reading from the peer pauses
const SEND_HIGH_WATER = 1 << 20;    // bytes waiting for the peer before a send's reply waits for them to drain
const SESSION_UNSENT_MAX = 2 << 20; // bytes of a session waiting for their peers before the session stops reading calls
const SESSION_READ_MAX = 8 << 20;   // received bytes held per session before reading from its peers pauses
const LINGER_MS = 10000;            // a closed socket's unsent bytes get this long (absolute) to go out, then it is destroyed
const FD_BASE = 64;                 // the first socket number (clear of the client's own file descriptors)
const SERVICES = { http: 80, https: 443, www: 80, 'http-alt': 8080 };

const NODE_ERRNO = {
  ECONNREFUSED: E.ECONNREFUSED, ECONNRESET: E.ECONNRESET, ETIMEDOUT: E.ETIMEDOUT, EHOSTUNREACH: E.EHOSTUNREACH,
  ENETUNREACH: E.ENETUNREACH, EPIPE: E.EPIPE, ECONNABORTED: E.ECONNABORTED, EADDRNOTAVAIL: E.EADDRNOTAVAIL, EACCES: E.EACCES,
  EPERM: E.EPERM, ENETDOWN: E.ENETDOWN, EHOSTDOWN: E.EHOSTDOWN, EAFNOSUPPORT: E.EAFNOSUPPORT, EINVAL: E.EINVAL,
  EADDRINUSE: E.EADDRINUSE, ENOBUFS: E.ENOBUFS, EMFILE: E.EMFILE, ENFILE: E.ENFILE, ENOTCONN: E.ENOTCONN,
  ERR_SOCKET_CLOSED: E.EPIPE, ERR_STREAM_DESTROYED: E.EPIPE, ERR_STREAM_WRITE_AFTER_END: E.EPIPE,
};
export const errnoOf = (err) => NODE_ERRNO[err?.code] ?? E.EIO;

// The EAI_* code (musl numbering) for a failed dns.lookup.
export const lookupErrorCode = (err) => ({ ENOTFOUND: EAI.NONAME, ENODATA: EAI.NONAME, EAI_AGAIN: EAI.AGAIN, ETIMEOUT: EAI.AGAIN,
  EAI_FAIL: EAI.FAIL, EAI_MEMORY: EAI.MEMORY, EAI_FAMILY: EAI.FAMILY, EAI_NODATA: EAI.NONAME, EAI_NONAME: EAI.NONAME }[err?.code] ?? EAI.FAIL);

// A host name a lookup may be asked for: letters, digits, dots, hyphens and underscores, at most 253 characters.
export const lookupableName = (name) => typeof name === 'string' && name.length <= 253 && /^[A-Za-z0-9._-]+$/.test(name);

// A TCP connection to an address literal (family 4 or 6) that the egress policy allowed. net never resolves anything
// here: the lookup it would use refuses.
export function connectLiteral(address, port, family) {
  const sock = new Socket({ allowHalfOpen: true });
  sock.connect({ host: address, port, family, lookup: (_h, _o, cb) => cb(Object.assign(new Error('no lookups here'), { code: 'EACCES' })) });
  return sock;
}

// Minimum reply sizes per function (the client's result struct), for error replies.
const MIN_REPLY = { [MSG.SOCKETPAIR]: RESULT_HEADER + 8, [MSG.ACCEPT]: RESULT_HEADER + 4, [MSG.GETSOCKNAME]: RESULT_HEADER + 4,
  [MSG.GETPEERNAME]: RESULT_HEADER + 4, [MSG.RECVFROM]: RESULT_HEADER + 8, [MSG.GETADDRINFO]: GAI_RESULT };
const minReply = (fn) => MIN_REPLY[fn] ?? (Object.values(MSG).includes(fn) ? RESULT_HEADER : GAI_RESULT);

function reply(callId, ret, errno, size = RESULT_HEADER) {
  const b = Buffer.alloc(Math.max(size, RESULT_HEADER));
  b.writeInt32LE(callId | 0, 0);
  b.writeInt32LE(ret | 0, 4);
  b.writeInt32LE(errno | 0, 8);
  return b;
}

// musl sockaddr_in / sockaddr_in6 from an address string and port.
export function encodeSockaddr(address, port) {
  if (isIPv4(address)) {
    const b = Buffer.alloc(16);
    b.writeUInt16LE(AF.INET, 0);
    b.writeUInt16BE(port, 2);
    address.split('.').forEach((o, i) => { b[4 + i] = Number(o); });
    return b;
  }
  const bytes = parseIPv6(address || '::');
  const b = Buffer.alloc(28);
  b.writeUInt16LE(AF.INET6, 0);
  b.writeUInt16BE(port, 2);
  (bytes || Buffer.alloc(16)).copy(b, 8);
  return b;
}

// {family, address, port} from a musl sockaddr, or {error: errno}.
export function decodeSockaddr(buf) {
  if (buf.length < 2) return { error: E.EINVAL };
  const family = buf.readUInt16LE(0);
  if (family === AF.INET) {
    if (buf.length < 16) return { error: E.EINVAL };
    return { family, port: buf.readUInt16BE(2), address: `${buf[4]}.${buf[5]}.${buf[6]}.${buf[7]}` };
  }
  if (family === AF.INET6) {
    if (buf.length < 28) return { error: E.EINVAL };
    return { family, port: buf.readUInt16BE(2), address: formatIPv6(buf.subarray(8, 24)) };
  }
  return { error: E.EAFNOSUPPORT };
}

const cstring = (buf, from, max) => {
  const end = buf.indexOf(0, from);
  return buf.toString('utf8', from, end < 0 || end > from + max ? Math.min(buf.length, from + max) : end);
};

// Name lookups at once by default, all sessions together: dns.lookup runs getaddrinfo on libuv's thread pool
// (UV_THREADPOOL_SIZE, 4 by default), which also reads the static files; one thread is left for those.
const defaultMaxLookups = () => Math.max(1, (Number(process.env.UV_THREADPOOL_SIZE) || 4) - 1);

// Shared accounting of sockets and sessions: per client address and in total; bytes sent and not yet written out;
// name lookups running.
export class Accounting {
  constructor({ maxSocketsPerIp = 128, maxSockets = 1024, maxUnsent = 64 << 20, maxLookups = defaultMaxLookups() } = {}) {
    this.maxSocketsPerIp = maxSocketsPerIp;
    this.maxSockets = maxSockets;
    this.maxUnsent = maxUnsent;
    this.maxLookups = maxLookups;
    this.byIp = new Map();
    this.total = 0;
    this.unsent = 0;
    this.lookups = 0;
    this.lookupWaiting = [];  // bounded by the sessions' own lookup limits
  }
  // Runs start() when fewer than maxLookups lookups run (in order of asking). start() returns true when it began a
  // lookup, which then holds its place until lookupDone(): until getaddrinfo returns, not until a session's timeout,
  // because a timeout does not stop getaddrinfo's thread. false (the asker gave up meanwhile) frees the place at once.
  lookupSlot(start) { this.lookupWaiting.push(start); this.pumpLookups(); }
  lookupDone() { --this.lookups; this.pumpLookups(); }
  pumpLookups() {
    while (this.lookups < this.maxLookups && this.lookupWaiting.length) {
      const start = this.lookupWaiting.shift();
      ++this.lookups;
      if (!start()) --this.lookups;
    }
  }
  reserveUnsent(n) {
    if (this.unsent > 0 && this.unsent + n > this.maxUnsent) return false;
    this.unsent += n;
    return true;
  }
  releaseUnsent(n) { this.unsent -= n; }
  acquire(ip) {
    if (this.total >= this.maxSockets) return E.ENFILE;
    const n = this.byIp.get(ip) || 0;
    if (n >= this.maxSocketsPerIp) return E.EMFILE;
    this.byIp.set(ip, n + 1);
    ++this.total;
    return 0;
  }
  release(ip) {
    const n = (this.byIp.get(ip) || 0) - 1;
    if (n > 0) this.byIp.set(ip, n); else this.byIp.delete(ip);
    --this.total;
  }
}

// One WebSocket's proxied sockets. `send(buffer)` writes a reply; options: policy (EgressPolicy), accounting, clientIp,
// maxSockets (per session), maxPending (calls awaiting a reply), connectTimeoutMs, idleTimeoutMs, lingerMs, lookupTimeoutMs,
// maxLookups (concurrent getaddrinfo per session), log(level, text), onViolation(reason) (the session should close),
// flow(blocked) (stop or resume reading this session's calls), writable() (false: the client is not reading replies).
export class ProxySession {
  constructor(send, opts) {
    this.out = send;
    this.o = {
      maxSockets: 64, maxPending: 512, connectTimeoutMs: 30000, idleTimeoutMs: 300000, lookupTimeoutMs: 10000, maxLookups: 16,
      log: () => {}, onViolation: () => {}, flow: () => {}, lookup, ...opts,
    };
    this.sockets = new Map();
    this.lingering = new Set(); // closed by the client, unsent bytes still going out: counted in every limit until gone
    this.pending = 0;
    this.lookups = 0;
    this.unsent = 0;      // bytes of this session written to peers and not yet out
    this.received = 0;    // bytes of this session received from peers and not yet recv'd
    this.blocked = false; // reading calls is paused (flow)
    this.lastCall = Date.now();
    this.closed = false;
    this.stats = { calls: 0, sockets: 0, connects: 0, blocked: 0, bytesUp: 0, bytesDown: 0 };
  }

  send(buf) { if (!this.closed) this.out(buf); }

  // Calls whose reply comes later count against maxPending.
  hold() {
    if (++this.pending > this.o.maxPending) { this.o.onViolation('too many calls waiting for a reply'); return false; }
    return true;
  }
  done() { --this.pending; }

  // No sockets and no calls waiting: closing the session loses nothing but the page's network (servers evict these).
  idleFor(now = Date.now()) { return this.sockets.size === 0 && this.pending === 0 ? now - this.lastCall : 0; }

  // Stops reading calls while a send waits for its peer or too much waits to be sent, as the C proxy's blocking send.
  updateFlow() {
    let blocked = !this.closed && this.unsent > SESSION_UNSENT_MAX;
    if (!this.closed && !blocked) for (const s of this.sockets.values()) if (s.sendWaiters.length) { blocked = true; break; }
    if (blocked !== this.blocked) { this.blocked = blocked; this.o.flow(blocked); }
  }

  handle(buf) {
    if (this.closed) return;
    if (buf.length < 8) { this.o.log('debug', `ignored a ${buf.length}-byte message`); return; }
    ++this.stats.calls;
    this.lastCall = Date.now();
    const callId = buf.readInt32LE(0), fn = buf.readInt32LE(4);
    const need = { [MSG.SOCKET]: 20, [MSG.SHUTDOWN]: 16, [MSG.CONNECT]: 16, [MSG.GETSOCKNAME]: 16, [MSG.GETPEERNAME]: 16,
                   [MSG.SEND]: 20, [MSG.RECV]: 20, [MSG.GETSOCKOPT]: 24, [MSG.SETSOCKOPT]: 24, [MSG.GETADDRINFO]: 2204 }[fn];
    if (need !== undefined && buf.length < need) return this.send(reply(callId, -1, E.EINVAL, minReply(fn)));
    switch (fn) {
      case MSG.SOCKET: return this.socket(callId, buf);
      case MSG.SHUTDOWN: return this.shutdown(callId, buf);
      case MSG.CONNECT: return this.connect(callId, buf);
      case MSG.GETSOCKNAME: return this.sockname(callId, buf, false);
      case MSG.GETPEERNAME: return this.sockname(callId, buf, true);
      case MSG.SEND: return this.sendCall(callId, buf);
      case MSG.RECV: return this.recv(callId, buf);
      case MSG.GETSOCKOPT: return this.getsockopt(callId, buf);
      case MSG.SETSOCKOPT: return this.setsockopt(callId, buf);
      case MSG.GETADDRINFO: return this.getaddrinfo(callId, buf);
      default:
        this.o.log('info', `refused socket call ${fn}`);
        return this.send(reply(callId, -1, E.EACCES, minReply(fn)));
    }
  }

  // --- socket, shutdown, close -----------------------------------------------------------------------------------------
  socket(callId, buf) {
    const domain = buf.readInt32LE(8), type = buf.readInt32LE(12), protocol = buf.readInt32LE(16);
    // The client's musl constants, checked as such (never the server's own numbering).
    const baseType = type & ~(SOCK.NONBLOCK | SOCK.CLOEXEC);
    if ((domain !== AF.INET && domain !== AF.INET6) || baseType !== SOCK.STREAM || (protocol !== 0 && protocol !== IPPROTO_TCP)) {
      this.o.log('debug', `refused socket(domain ${domain}, type ${type}, protocol ${protocol}): outgoing TCP only`);
      return this.send(reply(callId, -1, E.EACCES));
    }
    if (this.sockets.size + this.lingering.size >= this.o.maxSockets) return this.send(reply(callId, -1, E.EMFILE));
    const err = this.o.accounting ? this.o.accounting.acquire(this.o.clientIp) : 0;
    if (err) return this.send(reply(callId, -1, err));
    let fd = FD_BASE;
    while (this.sockets.has(fd)) ++fd;
    this.sockets.set(fd, {
      fd, family: domain, state: 'new', sock: null, chunks: [], buffered: 0, unsent: 0, eof: false, error: 0, readShut: false, writeShut: false,
      recvQueue: [], sendWaiters: [], connectCall: null, nodelay: false, keepalive: false, keepIdleMs: 0, rcvTimeoutMs: 0, soError: 0,
    });
    ++this.stats.sockets;
    this.send(reply(callId, fd, 0));
  }

  get(fd) { return this.sockets.get(fd); }

  // Removes the socket from the session (its number becomes free) and closes the connection, as the C proxy's close(fd).
  // A graceful release of a connection with unsent bytes lingers until they are written out (then destroyed, nothing more
  // is read from the peer) or LINGER_MS pass, whatever the peer does; until its 'close' it stays counted in the session's,
  // the address's and the total socket limits and in the total unsent bytes (no longer in the session's flow control).
  release(s, { graceful = true } = {}) {
    if (!this.sockets.has(s.fd)) return;
    this.sockets.delete(s.fd);
    if (s.connectCall) { this.finishConnect(s, -1, E.ECONNABORTED); }
    for (const r of s.recvQueue.splice(0)) { clearTimeout(r.timer); this.done(); this.send(reply(r.callId, 0, 0)); }
    for (const w of s.sendWaiters.splice(0)) { this.done(); this.send(reply(w.callId, w.length, 0)); }
    this.dropReceived(s);
    s.state = 'closed';
    let freed = false;
    const free = () => {
      if (freed) return;
      freed = true;
      this.lingering.delete(s);
      this.settleUnsent(s);
      this.o.accounting?.release(this.o.clientIp);
      this.updateFlow();
      this.resumePeers();
    };
    const sock = s.sock;
    if (sock) {
      sock.removeAllListeners('data');
      sock.on('error', () => {});
    }
    if (sock && !sock.destroyed && graceful && !this.closed && s.unsent > 0 && !sock.writableFinished) {
      this.lingering.add(s);
      this.unsent -= s.unsent;  // the session's calls no longer wait for these bytes (the total still counts them)
      s.detached = true;
      sock.pause();
      const timer = setTimeout(() => sock.destroy(), this.o.lingerMs ?? LINGER_MS);
      timer.unref?.();
      sock.once('close', () => { clearTimeout(timer); free(); });
      sock.once('finish', () => sock.destroy());
      sock.end();
      this.updateFlow();
      return;
    }
    sock?.destroy();
    free();
  }

  // The connection is gone (or leaves the session): its unsent bytes no longer count, whatever write callbacks follow.
  settleUnsent(s) {
    if (!s.detached) this.unsent -= s.unsent;
    this.o.accounting?.releaseUnsent(s.unsent);
    s.unsent = 0;
    s.settled = true;
  }

  dropReceived(s) {
    this.received -= s.buffered;
    s.chunks = [];
    s.buffered = 0;
  }

  shutdown(callId, buf) {
    const s = this.get(buf.readInt32LE(8)), how = buf.readInt32LE(12);
    if (!s) return this.send(reply(callId, -1, E.EBADF));
    if (how < 0 || how > 2) return this.send(reply(callId, -1, E.EINVAL));
    const connected = s.state === 'connected';
    if (s.state === 'connecting') this.finishConnect(s, -1, E.ECONNABORTED), s.sock?.destroy();
    if (how === 0 || how === 2) {
      s.readShut = true;
      this.dropReceived(s);
      if (s.sock && !s.sock.destroyed) s.sock.resume();
      this.resumePeers();
      this.serveRecvs(s);
    }
    if ((how === 1 || how === 2) && !s.writeShut) {
      s.writeShut = true;
      if (connected && s.sock && !s.sock.destroyed) s.sock.end();
    }
    if (how === 2) this.release(s);  // SHUT_RDWR is the client's close (the C proxy patch: always)
    this.send(reply(callId, connected ? 0 : -1, connected ? 0 : E.ENOTCONN));
  }

  close() {
    if (this.closed) return;
    this.closed = true;
    for (const s of [...this.sockets.values()]) this.release(s, { graceful: false });
    for (const s of this.lingering) s.sock.destroy();  // their 'close' frees them
  }

  // --- connect -----------------------------------------------------------------------------------------------------------
  connect(callId, buf) {
    const s = this.get(buf.readInt32LE(8));
    if (!s) return this.send(reply(callId, -1, E.EBADF));
    if (s.state === 'connecting') return this.send(reply(callId, -1, E.EALREADY));
    if (s.state !== 'new') return this.send(reply(callId, -1, s.state === 'connected' ? E.EISCONN : E.EBADF));
    const len = Math.min(buf.readUInt32LE(12), buf.length - 16);
    const a = decodeSockaddr(buf.subarray(16, 16 + len));
    if (a.error) return this.send(reply(callId, -1, a.error));
    if (a.family !== s.family) return this.send(reply(callId, -1, E.EAFNOSUPPORT));
    const why = this.o.policy ? this.o.policy.check(a.address, a.port) : null;
    if (why) {
      ++this.stats.blocked;
      this.o.log('info', `egress: refused ${a.family === AF.INET6 ? `[${a.address}]` : a.address}:${a.port}: ${why}`);
      return this.send(reply(callId, -1, E.EACCES));
    }
    if (!this.hold()) return;
    ++this.stats.connects;
    s.state = 'connecting';
    s.connectCall = callId;
    s.peer = a;
    const sock = connectLiteral(a.address, a.port, a.family === AF.INET6 ? 6 : 4);
    s.sock = sock;
    s.connectTimer = setTimeout(() => { this.finishConnect(s, -1, E.ETIMEDOUT); sock.destroy(); }, this.o.connectTimeoutMs);
    sock.once('connect', () => {
      if (s.state !== 'connecting') return;
      s.state = 'connected';
      sock.setNoDelay(s.nodelay);
      if (s.keepalive) sock.setKeepAlive(true, s.keepIdleMs);
      if (this.o.idleTimeoutMs > 0) sock.setTimeout(this.o.idleTimeoutMs, () => { s.error ||= E.ETIMEDOUT; s.soError ||= E.ETIMEDOUT; sock.destroy(); this.serveRecvs(s); });
      if (s.writeShut) sock.end();
      this.finishConnect(s, 0, 0);
    });
    sock.on('data', (d) => {
      if (s.readShut) return;
      this.stats.bytesDown += d.length;
      s.chunks.push(d);
      s.buffered += d.length;
      this.received += d.length;
      this.serveRecvs(s);
    });
    sock.on('end', () => { s.eof = true; this.serveRecvs(s); });
    sock.on('error', (err) => {
      const e = errnoOf(err);
      if (s.state === 'connecting') { this.finishConnect(s, -1, e); return; }
      s.error ||= e;
      s.soError ||= e;
      this.serveRecvs(s);
      this.failSends(s, e);
    });
    sock.on('close', () => { s.eof = true; this.settleUnsent(s); this.serveRecvs(s); this.failSends(s, E.EPIPE); });
    sock.on('drain', () => this.drainSends(s));
  }

  finishConnect(s, ret, errno) {
    if (s.connectCall === null) return;
    const callId = s.connectCall;
    s.connectCall = null;
    clearTimeout(s.connectTimer);
    if (ret !== 0 && s.state === 'connecting') s.state = 'failed';
    this.done();
    this.send(reply(callId, ret, errno));
  }

  // --- send / recv -------------------------------------------------------------------------------------------------------
  sendCall(callId, buf) {
    const s = this.get(buf.readInt32LE(8));
    const length = buf.readUInt32LE(12), flags = buf.readInt32LE(16);
    if (!s) return this.send(reply(callId, -1, E.EBADF));
    if (s.writeShut) return this.send(reply(callId, -1, E.EPIPE));
    if (s.error) { const e = s.error; s.error = 0; s.soError = 0; return this.send(reply(callId, -1, e)); }
    if (s.state !== 'connected' || !s.sock || s.sock.destroyed) return this.send(reply(callId, -1, s.state === 'connected' ? E.EPIPE : E.ENOTCONN));
    const n = Math.min(length, buf.length - 20);
    if (n <= 0) return this.send(reply(callId, 0, 0));
    if ((flags & MSGF.DONTWAIT) && s.sock.writableLength >= SEND_HIGH_WATER) return this.send(reply(callId, -1, E.EAGAIN));
    if (this.o.accounting && !this.o.accounting.reserveUnsent(n)) return this.send(reply(callId, -1, E.ENOBUFS));
    this.stats.bytesUp += n;
    s.unsent += n;
    this.unsent += n;
    s.sock.write(buf.subarray(20, 20 + n), () => this.wrote(s, n));
    if (s.sock.writableLength <= SEND_HIGH_WATER) { this.send(reply(callId, n, 0)); return this.updateFlow(); }
    if (!this.hold()) return;
    s.sendWaiters.push({ callId, length: n });
    this.updateFlow();
  }

  // A send's bytes went out (or failed): no longer counted as waiting.
  wrote(s, n) {
    if (s.settled) return;  // settleUnsent() already took its unsent bytes off
    s.unsent -= n;
    if (!s.detached) this.unsent -= n;
    this.o.accounting?.releaseUnsent(n);
    this.updateFlow();
  }

  drainSends(s) {
    if (!s.sock || s.sock.writableLength > SEND_HIGH_WATER) return;
    for (const w of s.sendWaiters.splice(0)) { this.done(); this.send(reply(w.callId, w.length, 0)); }
    this.updateFlow();
  }

  failSends(s, errno) {
    for (const w of s.sendWaiters.splice(0)) { this.done(); this.send(reply(w.callId, -1, errno)); }
    this.updateFlow();
  }

  recv(callId, buf) {
    const s = this.get(buf.readInt32LE(8));
    const length = Math.min(buf.readUInt32LE(12), MAX_RECV), flags = buf.readInt32LE(16);
    if (!s) return this.send(reply(callId, -1, E.EBADF));
    if (s.state === 'new' || s.state === 'connecting') return this.send(reply(callId, -1, E.ENOTCONN));
    if (length === 0) return this.send(reply(callId, 0, 0));
    if (!this.hold()) return;
    const r = { callId, length, flags, timer: null };
    s.recvQueue.push(r);
    this.serveRecvs(s);
    if (s.recvQueue.includes(r)) {
      if (flags & MSGF.DONTWAIT) { s.recvQueue.splice(s.recvQueue.indexOf(r), 1); this.done(); return this.send(reply(callId, -1, E.EAGAIN)); }
      if (s.rcvTimeoutMs > 0) {
        r.timer = setTimeout(() => {
          const i = s.recvQueue.indexOf(r);
          if (i < 0) return;
          s.recvQueue.splice(i, 1);
          this.done();
          this.send(reply(callId, -1, E.EAGAIN));
        }, s.rcvTimeoutMs);
      }
    }
  }

  // Answers queued recvs in order while there are bytes, an end of stream or an error for them.
  serveRecvs(s) {
    this.serveQueue(s);
    this.adjustPeer(s);
  }

  // Reads from the peer while the socket holds less than READ_HIGH_WATER and the session less than SESSION_READ_MAX, or
  // while a recv waits for the socket and the client reads replies (so a blocking recv is never starved by other sockets).
  adjustPeer(s) {
    const sock = s.sock;
    if (!sock || sock.destroyed || s.readShut || s.state === 'closed') return;
    const wanted = s.recvQueue.length > 0 && (!this.o.writable || this.o.writable());
    if (s.buffered >= READ_HIGH_WATER || (!wanted && this.received >= SESSION_READ_MAX)) { if (!sock.isPaused()) sock.pause(); }
    else if (sock.isPaused() && s.buffered < READ_HIGH_WATER / 2 && (wanted || this.received < SESSION_READ_MAX / 2)) sock.resume();
  }

  serveQueue(s) {
    while (s.recvQueue.length) {
      if (this.o.writable && !this.o.writable()) return;  // the client is not reading: flush() continues
      const r = s.recvQueue[0];
      const ended = s.eof || s.readShut || s.state === 'closed' || s.state === 'failed';
      if (s.buffered > 0 && !s.readShut) {
        if ((r.flags & MSGF.WAITALL) && s.buffered < r.length && !ended && !s.error) return;
        const n = Math.min(r.length, s.buffered);
        const out = reply(r.callId, n, 0, RESULT_HEADER + n);
        let at = RESULT_HEADER, left = n;
        for (let i = 0; left > 0; ++i) {
          const c = s.chunks[i], k = Math.min(c.length, left);
          c.copy(out, at, 0, k);
          at += k; left -= k;
        }
        if (!(r.flags & MSGF.PEEK)) this.consume(s, n);
        this.finishRecv(s, out);
        continue;
      }
      if (s.error && !s.readShut) {
        const e = s.error;
        s.error = 0;
        this.finishRecv(s, reply(r.callId, -1, e));
        continue;
      }
      if (ended) { this.finishRecv(s, reply(r.callId, 0, 0)); continue; }
      return;
    }
  }

  // Continues answering recvs after the WebSocket drained.
  flush() {
    for (const s of this.sockets.values()) this.serveRecvs(s);
    this.resumePeers();
  }

  finishRecv(s, out) {
    const r = s.recvQueue.shift();
    clearTimeout(r.timer);
    this.done();
    this.send(out);
  }

  consume(s, n) {
    s.buffered -= n;
    this.received -= n;
    while (n > 0) {
      const c = s.chunks[0];
      if (c.length <= n) { s.chunks.shift(); n -= c.length; }
      else { s.chunks[0] = c.subarray(n); n = 0; }
    }
    this.resumePeers();
  }

  // Reads again from peers paused by the per-socket or per-session limit, once under them.
  resumePeers() {
    if (this.closed) return;
    for (const s of this.sockets.values()) this.adjustPeer(s);
  }

  // --- names and options ------------------------------------------------------------------------------------------------
  sockname(callId, buf, peer) {
    const s = this.get(buf.readInt32LE(8)), want = buf.readUInt32LE(12);
    if (!s) return this.send(reply(callId, -1, E.EBADF, RESULT_HEADER + 4));
    let address, port;
    if (peer) {
      if (s.state !== 'connected' || !s.sock?.remoteAddress) return this.send(reply(callId, -1, E.ENOTCONN, RESULT_HEADER + 4));
      address = s.sock.remoteAddress; port = s.sock.remotePort;
    } else if (s.sock?.localAddress) {
      address = s.sock.localAddress; port = s.sock.localPort;
    } else {
      address = s.family === AF.INET ? '0.0.0.0' : '::'; port = 0;
    }
    const sa = encodeSockaddr(address, port);
    const copy = Math.min(sa.length, want);
    const out = reply(callId, 0, 0, RESULT_HEADER + 4 + copy);
    out.writeInt32LE(sa.length, RESULT_HEADER);
    sa.copy(out, RESULT_HEADER + 4, 0, copy);
    this.send(out);
  }

  getsockopt(callId, buf) {
    const s = this.get(buf.readInt32LE(8));
    const level = buf.readInt32LE(12), name = buf.readInt32LE(16), len = buf.readUInt32LE(20);
    if (!s) return this.send(reply(callId, -1, E.EBADF));
    if (len < 4) return this.send(reply(callId, -1, E.EINVAL));
    let value = null;
    if (level === SOL_SOCKET) {
      if (name === SO.ERROR) { value = s.soError; s.soError = 0; }
      else if (name === SO.TYPE) value = SOCK.STREAM;
      else if (name === SO.DOMAIN) value = s.family;
      else if (name === SO.PROTOCOL) value = IPPROTO_TCP;
      else if (name === SO.KEEPALIVE) value = s.keepalive ? 1 : 0;
      else if (name === SO.ACCEPTCONN) value = 0;
      else if (name === SO.SNDBUF || name === SO.RCVBUF) value = 131072;
    } else if (level === IPPROTO_TCP) {
      if (name === TCP.NODELAY) value = s.nodelay ? 1 : 0;
    }
    if (value === null) return this.send(reply(callId, -1, E.ENOPROTOOPT));
    // The value follows the header directly: where the bridge client reads it (see the top of this file).
    const out = reply(callId, 0, 0, RESULT_HEADER + 4);
    out.writeInt32LE(value, RESULT_HEADER);
    this.send(out);
  }

  setsockopt(callId, buf) {
    const s = this.get(buf.readInt32LE(8));
    const level = buf.readInt32LE(12), name = buf.readInt32LE(16), len = Math.max(0, Math.min(buf.readInt32LE(20), buf.length - 24));
    if (!s) return this.send(reply(callId, -1, E.EBADF));
    const v = buf.subarray(24, 24 + len);
    const int = len >= 4 ? v.readInt32LE(0) : null;
    let ok = false;
    if (level === SOL_SOCKET) {
      if (name === SO.KEEPALIVE && int !== null) { s.keepalive = !!int; if (s.state === 'connected') s.sock.setKeepAlive(s.keepalive, s.keepIdleMs); ok = true; }
      else if (name === SO.RCVTIMEO && len >= 8) {
        // struct timeval: 64-bit time_t on wasm32 musl (16 bytes), or two 32-bit fields.
        const sec = len >= 16 ? Number(v.readBigInt64LE(0)) : v.readInt32LE(0), usec = len >= 16 ? v.readInt32LE(8) : v.readInt32LE(4);
        const ms = sec * 1000 + Math.floor(usec / 1000);
        s.rcvTimeoutMs = ms > 0 && ms <= 0x7fffffff ? ms : 0;  // past setTimeout's range (24.8 days): no timeout
        ok = true;
      } else if ([SO.REUSEADDR, SO.REUSEPORT, SO.SNDBUF, SO.RCVBUF, SO.LINGER, SO.SNDTIMEO].includes(name)) ok = true;  // accepted, no effect
    } else if (level === IPPROTO_TCP) {
      if (name === TCP.NODELAY && int !== null) { s.nodelay = !!int; if (s.state === 'connected') s.sock.setNoDelay(s.nodelay); ok = true; }
      else if (name === TCP.KEEPIDLE && int !== null) { s.keepIdleMs = Math.max(0, int) * 1000; ok = true; }
      else if ([TCP.KEEPINTVL, TCP.KEEPCNT, TCP.MAXSEG].includes(name)) ok = true;
    }
    this.send(ok ? reply(callId, 0, 0) : reply(callId, -1, E.ENOPROTOOPT));
  }

  // --- getaddrinfo -------------------------------------------------------------------------------------------------------
  getaddrinfo(callId, buf) {
    const node = cstring(buf, 8, MAX_NODE_LEN), service = cstring(buf, 8 + MAX_NODE_LEN, MAX_SERVICE_LEN);
    const at = 8 + MAX_NODE_LEN + MAX_SERVICE_LEN;
    const hasHints = buf.readInt32LE(at) !== 0;
    const flags = hasHints ? buf.readInt32LE(at + 4) : AI.V4MAPPED | AI.ADDRCONFIG;
    const family = hasHints ? buf.readInt32LE(at + 8) : AF.UNSPEC;
    const socktype = hasHints ? buf.readInt32LE(at + 12) : 0;
    const protocol = hasHints ? buf.readInt32LE(at + 16) : 0;
    const fail = (code) => this.send(reply(callId, code, 0, GAI_RESULT));
    if (family !== AF.UNSPEC && family !== AF.INET && family !== AF.INET6) return fail(EAI.FAMILY);
    if (socktype !== 0 && socktype !== SOCK.STREAM && socktype !== SOCK.DGRAM) return fail(EAI.SOCKTYPE);
    // The port.
    let port = 0;
    if (service) {
      if (/^\d+$/.test(service)) port = Number(service);
      else if (flags & AI.NUMERICSERV) return fail(EAI.NONAME);
      else if (Object.hasOwn(SERVICES, service.toLowerCase())) port = SERVICES[service.toLowerCase()];
      else return fail(EAI.SERVICE);
      if (port > 65535) return fail(EAI.SERVICE);
    }
    if (!node && !service) return fail(EAI.NONAME);
    const answer = (addresses) => {
      const types = socktype ? [socktype] : [SOCK.STREAM, SOCK.DGRAM];
      const entries = [];
      for (const a of addresses) {
        if (family === AF.INET && a.family !== 4) continue;
        if (family === AF.INET6 && a.family !== 6) continue;
        const sa = encodeSockaddr(a.address, port);
        for (const t of types) entries.push({ t, sa, proto: protocol || (t === SOCK.STREAM ? IPPROTO_TCP : 17), fam: a.family === 4 ? AF.INET : AF.INET6 });
      }
      if (!entries.length) return fail(EAI.NONAME);
      const out = reply(callId, 0, 0, GAI_RESULT + entries.reduce((n, e) => n + 20 + e.sa.length, 0));
      if (flags & AI.CANONNAME) out.write(node.slice(0, MAX_NODE_LEN - 1), RESULT_HEADER, 'utf8');
      out.writeInt32LE(entries.length, RESULT_HEADER + MAX_NODE_LEN);
      let o = GAI_RESULT;
      for (const e of entries) {
        out.writeInt32LE(flags, o); out.writeInt32LE(e.fam, o + 4); out.writeInt32LE(e.t, o + 8); out.writeInt32LE(e.proto, o + 12);
        out.writeInt32LE(e.sa.length, o + 16);
        e.sa.copy(out, o + 20);
        o += 20 + e.sa.length;
      }
      this.send(out);
    };
    // No name: the loopback (or, passive, the wildcard) addresses, as getaddrinfo does.
    if (!node) {
      const v4 = flags & AI.PASSIVE ? '0.0.0.0' : '127.0.0.1', v6 = flags & AI.PASSIVE ? '::' : '::1';
      return answer([{ address: v6, family: 6 }, { address: v4, family: 4 }]);
    }
    const literal = isIPv4(node) ? 4 : isIPv6(node.replace(/%.*$/, '')) ? 6 : 0;
    if (literal) return answer([{ address: node.replace(/%.*$/, ''), family: literal }]);
    if (flags & AI.NUMERICHOST) return fail(EAI.NONAME);
    if (!lookupableName(node)) return fail(EAI.NONAME);
    if (this.lookups >= this.o.maxLookups) return fail(EAI.AGAIN);
    if (!this.hold()) return;
    ++this.lookups;
    let finished = false;
    const finish = (fn) => { if (finished) return; finished = true; clearTimeout(timer); --this.lookups; this.done(); if (!this.closed) fn(); };
    const timer = setTimeout(() => finish(() => fail(EAI.AGAIN)), this.o.lookupTimeoutMs);
    const run = () => {
      if (finished || this.closed) { finish(() => {}); return false; }  // timed out (or closed) while waiting for a place
      this.o.lookup(node, { all: true, family: family === AF.INET ? 4 : family === AF.INET6 ? 6 : 0, order: 'verbatim' }, (err, addresses) => {
        this.o.accounting?.lookupDone();
        finish(() => {
          if (err) return fail(lookupErrorCode(err));
          answer(addresses);
        });
      });
      return true;
    };
    if (this.o.accounting) this.o.accounting.lookupSlot(run); else run();
  }
}
