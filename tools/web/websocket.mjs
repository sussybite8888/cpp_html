// websocket.mjs: the server side of RFC 6455 that tools/web/server.mjs needs, with Node built-ins only.
//
// Covers the opening handshake (acceptKey, checkUpgradeHeaders), framing with client masking required, fragmented
// messages with control frames between the fragments, ping/pong (answered, and sent as a keep-alive), the closing
// handshake, and a limit on the size of one message (frame lengths are checked before anything is buffered). No
// extensions (permessage-deflate is never negotiated, so RSV bits must be 0) and no subprotocol selection. Text messages
// must be valid UTF-8. Protocol errors close with 1002, oversize messages (or more than maxFragments fragments) with
// 1009, invalid UTF-8 with 1007. Backpressure: frames are read only while less than writeHighWater bytes wait to go to
// the peer (a client that sends pings or calls but does not read its answers stops being read), and while no other
// hold (pause(reason)) is in place; the pong timeout does not run while only such other holds are in place.
import { createHash } from 'node:crypto';
import { EventEmitter } from 'node:events';

const GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
const utf8 = new TextDecoder('utf-8', { fatal: true });

export function acceptKey(key) {
  return createHash('sha1').update(key + GUID).digest('base64');
}

// The Sec-WebSocket-Key of a valid upgrade request, or a reason it is not one.
export function checkUpgradeHeaders(req) {
  if (req.method !== 'GET') return { error: 'not a GET' };
  if (String(req.headers.upgrade || '').toLowerCase() !== 'websocket') return { error: 'not a WebSocket upgrade' };
  const connection = String(req.headers.connection || '').toLowerCase().split(',').map((s) => s.trim());
  if (!connection.includes('upgrade')) return { error: 'Connection is not Upgrade' };
  if (req.headers['sec-websocket-version'] !== '13') return { error: 'unsupported WebSocket version' };
  const key = req.headers['sec-websocket-key'];
  if (typeof key !== 'string' || !/^[A-Za-z0-9+/]{22}==$/.test(key)) return { error: 'bad Sec-WebSocket-Key' };
  return { key };
}

// A queue of received chunks that hands out exactly n bytes without concatenating everything received.
class ChunkQueue {
  constructor() { this.chunks = []; this.length = 0; }
  push(b) { if (b.length) { this.chunks.push(b); this.length += b.length; } }
  peek(n) {  // the first n bytes (n <= length), copied only when they span chunks
    if (this.chunks[0].length >= n) return this.chunks[0].subarray(0, n);
    const out = Buffer.allocUnsafe(n);
    let at = 0;
    for (const c of this.chunks) { const k = Math.min(c.length, n - at); c.copy(out, at, 0, k); at += k; if (at === n) break; }
    return out;
  }
  take(n) {
    const out = this.peek(n);
    let left = n;
    while (left > 0) {
      const c = this.chunks[0];
      if (c.length <= left) { this.chunks.shift(); left -= c.length; }
      else { this.chunks[0] = c.subarray(left); left = 0; }
    }
    this.length -= n;
    return out;  // may share memory with a received chunk: callers copy before changing it
  }
}

function frameHeader(opcode, length) {
  if (length < 126) return Buffer.from([0x80 | opcode, length]);
  if (length < 65536) { const h = Buffer.alloc(4); h[0] = 0x80 | opcode; h[1] = 126; h.writeUInt16BE(length, 2); return h; }
  const h = Buffer.alloc(10); h[0] = 0x80 | opcode; h[1] = 127; h.writeBigUInt64BE(BigInt(length), 2); return h;
}

function unmask(payload, mask) {
  for (let i = 0; i < payload.length; ++i) payload[i] ^= mask[i & 3];
  return payload;
}

// One accepted WebSocket on `socket` (after the 101 response). Events: 'message' (Buffer, isBinary), 'close' (code,
// reason) once when the connection is gone, 'error'. Options: maxMessage (bytes), maxFragments, writeHighWater (bytes),
// pingIntervalMs, pongTimeoutMs.
export class WebSocketConnection extends EventEmitter {
  constructor(socket, head, { maxMessage = 4 << 20, maxFragments = 1024, writeHighWater = 1 << 20, pingIntervalMs = 30000,
                              pongTimeoutMs = 60000, closeTimeoutMs = 5000 } = {}) {
    super();
    this.socket = socket;
    this.maxMessage = maxMessage;
    this.maxFragments = maxFragments;
    this.writeHighWater = writeHighWater;
    this.holds = new Set();      // reasons reading is paused ('write': the peer is not reading what is sent to it)
    this.parsing = false;
    this.closeTimeoutMs = closeTimeoutMs;
    this.queue = new ChunkQueue();
    this.fragments = null;       // {opcode, parts, length} of a fragmented message in progress
    this.closing = false;        // a close frame was sent
    this.closed = false;
    this.closeCode = 1006;
    this.closeReason = '';
    this.lastSeen = Date.now();
    socket.setNoDelay(true);
    socket.on('data', (d) => this.onData(d));
    socket.on('error', (e) => { if (this.listenerCount('error')) this.emit('error', e); });  // then 'close' follows
    socket.on('close', () => this.finish());
    socket.on('end', () => { if (!this.closing) this.close(1006); socket.end(); });
    socket.on('drain', () => this.resume('write'));
    if (pingIntervalMs > 0) {
      this.pinger = setInterval(() => {
        const exempt = this.holds.size > 0 && !this.holds.has('write');  // paused for the server's own reasons
        if (!exempt && Date.now() - this.lastSeen > pongTimeoutMs) { this.closeCode = 1006; socket.destroy(); return; }
        this.sendFrame(0x9, Buffer.alloc(0));
      }, pingIntervalMs);
      this.pinger.unref?.();
    }
    if (head && head.length) this.onData(head);
  }

  get bufferedAmount() { return this.socket.writableLength; }

  // Stops reading frames until every reason given is resumed.
  pause(reason) {
    if (this.closed) return;
    this.holds.add(reason);
    this.socket.pause();
  }

  resume(reason) {
    if (!this.holds.delete(reason) || this.holds.size || this.closed) return;
    this.lastSeen = Date.now();
    this.socket.resume();
    if (!this.parsing) this.parse();
  }

  send(data) {
    if (this.closing || this.closed) return false;
    return this.sendFrame(0x2, data);
  }

  sendFrame(opcode, payload) {
    if (this.closed || this.socket.destroyed) return false;
    this.socket.cork();
    this.socket.write(frameHeader(opcode, payload.length));
    const ok = payload.length ? this.socket.write(payload) : true;
    this.socket.uncork();
    return ok;
  }

  // Starts the closing handshake (or completes it); the socket is destroyed if the peer does not answer in time.
  close(code = 1000, reason = '') {
    if (this.closing || this.closed) return;
    this.closing = true;
    this.closeCode = code;
    this.closeReason = reason;
    if (code !== 1006 && code !== 1005) {
      const r = Buffer.from(String(reason).slice(0, 100));
      const body = Buffer.alloc(2 + r.length);
      body.writeUInt16BE(code, 0);
      r.copy(body, 2);
      this.sendFrame(0x8, body);
    }
    this.socket.end();
    this.closeTimer = setTimeout(() => this.socket.destroy(), this.closeTimeoutMs);
    this.closeTimer.unref?.();
  }

  terminate() { this.socket.destroy(); }

  finish() {
    if (this.closed) return;
    this.closed = true;
    clearInterval(this.pinger);
    clearTimeout(this.closeTimer);
    this.queue = new ChunkQueue();
    this.fragments = null;
    this.emit('close', this.closeCode, this.closeReason);
  }

  fail(code, why) {
    this.emit('protocolError', why);
    this.close(code, why);
    this.socket.removeAllListeners('data');
    this.socket.on('data', () => {});
  }

  onData(data) {
    this.lastSeen = Date.now();
    if (this.closed) return;
    this.queue.push(data);
    this.parse();
  }

  parse() {
    this.parsing = true;
    try { this.parseFrames(); } finally { this.parsing = false; }
  }

  parseFrames() {
    while (!this.closed && !this.holds.size && this.queue.length >= 2) {
      if (this.socket.writableLength > this.writeHighWater) { this.pause('write'); return; }
      const h = this.queue.peek(2);
      const fin = (h[0] & 0x80) !== 0, rsv = h[0] & 0x70, opcode = h[0] & 0x0f, masked = (h[1] & 0x80) !== 0;
      let len = h[1] & 0x7f, headerLen = 2;
      if (rsv) return this.fail(1002, 'RSV bits set without an extension');
      if (!masked) return this.fail(1002, 'client frames must be masked');
      const control = opcode >= 0x8;
      if (![0x0, 0x1, 0x2, 0x8, 0x9, 0xa].includes(opcode)) return this.fail(1002, `unknown opcode ${opcode}`);
      if (control && (!fin || len > 125)) return this.fail(1002, 'bad control frame');
      if (len === 126) {
        if (this.queue.length < 4) return;
        len = this.queue.peek(4).readUInt16BE(2);
        headerLen = 4;
      } else if (len === 127) {
        if (this.queue.length < 10) return;
        const big = this.queue.peek(10).readBigUInt64BE(2);
        if (big > BigInt(Number.MAX_SAFE_INTEGER)) return this.fail(1009, 'message too big');
        len = Number(big);
        headerLen = 10;
      }
      // The size limit applies before anything of the payload is buffered.
      const already = !control && this.fragments ? this.fragments.length : 0;
      if (!control && already + len > this.maxMessage) return this.fail(1009, 'message too big');
      if (this.queue.length < headerLen + 4 + len) return;
      this.queue.take(headerLen);
      const mask = Buffer.from(this.queue.take(4));
      const payload = unmask(len ? Buffer.from(this.queue.take(len)) : Buffer.alloc(0), mask);
      if (control) { this.onControl(opcode, payload); continue; }
      if (opcode === 0x0) {
        if (!this.fragments) return this.fail(1002, 'continuation without a message');
        if (this.fragments.parts.length >= this.maxFragments) return this.fail(1009, 'too many fragments');
        this.fragments.parts.push(payload);
        this.fragments.length += payload.length;
      } else {
        if (this.fragments) return this.fail(1002, 'new message inside a fragmented one');
        this.fragments = { opcode, parts: [payload], length: payload.length };
      }
      if (!fin) continue;
      const { opcode: op, parts } = this.fragments;
      this.fragments = null;
      const message = parts.length === 1 ? parts[0] : Buffer.concat(parts);
      if (op === 0x1) {
        try { utf8.decode(message); } catch { return this.fail(1007, 'text message is not UTF-8'); }
      }
      if (!this.closing) this.emit('message', message, op === 0x2);
    }
  }

  onControl(opcode, payload) {
    if (opcode === 0x9) { if (!this.closing) this.sendFrame(0xa, payload); return; }
    if (opcode === 0xa) return;
    // Close: echo the code (if any) and end.
    let code = 1005, reason = '';
    if (payload.length === 1) return this.fail(1002, 'bad close frame');
    if (payload.length >= 2) {
      code = payload.readUInt16BE(0);
      const valid = (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1011) || (code >= 3000 && code <= 4999);
      if (!valid) return this.fail(1002, `bad close code ${code}`);
      try { reason = utf8.decode(payload.subarray(2)); } catch { return this.fail(1007, 'close reason is not UTF-8'); }
    }
    if (!this.closing) {
      this.closing = true;
      this.closeCode = code;
      this.closeReason = reason;
      const body = code === 1005 ? Buffer.alloc(0) : payload.subarray(0, 2);
      this.sendFrame(0x8, body);
      this.socket.end();
      this.closeTimer = setTimeout(() => this.socket.destroy(), this.closeTimeoutMs);
      this.closeTimer.unref?.();
    } else {
      this.socket.destroy();
    }
  }
}

// A minimal masking client frame encoder, for tests and tools (tools/web/test_server.mjs).
export function encodeClientFrame(opcode, payload, { fin = true, mask = null, rsv = 0, lengthOverride = null } = {}) {
  payload = Buffer.from(payload);
  const m = mask || Buffer.from([0x12, 0x34, 0x56, 0x78]);
  const len = lengthOverride ?? payload.length;
  let head;
  if (len < 126) head = Buffer.from([(fin ? 0x80 : 0) | rsv | opcode, 0x80 | len]);
  else if (len < 65536) { head = Buffer.alloc(4); head[0] = (fin ? 0x80 : 0) | rsv | opcode; head[1] = 0x80 | 126; head.writeUInt16BE(len, 2); }
  else { head = Buffer.alloc(10); head[0] = (fin ? 0x80 : 0) | rsv | opcode; head[1] = 0x80 | 127; head.writeBigUInt64BE(BigInt(len), 2); }
  const body = Buffer.from(payload);
  for (let i = 0; i < body.length; ++i) body[i] ^= m[i & 3];
  return Buffer.concat([head, m, body]);
}

// Parses unmasked server frames from `buf`; returns {frames: [{fin, opcode, payload}], rest}.
export function decodeServerFrames(buf) {
  const frames = [];
  let at = 0;
  for (;;) {
    if (buf.length - at < 2) break;
    const b0 = buf[at], b1 = buf[at + 1];
    let len = b1 & 0x7f, h = 2;
    if (len === 126) { if (buf.length - at < 4) break; len = buf.readUInt16BE(at + 2); h = 4; }
    else if (len === 127) { if (buf.length - at < 10) break; len = Number(buf.readBigUInt64BE(at + 2)); h = 10; }
    if (buf.length - at < h + len) break;
    frames.push({ fin: (b0 & 0x80) !== 0, opcode: b0 & 0x0f, masked: (b1 & 0x80) !== 0, payload: buf.subarray(at + h, at + h + len) });
    at += h + len;
  }
  return { frames, rest: buf.subarray(at) };
}
