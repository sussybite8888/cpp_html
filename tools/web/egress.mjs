// egress.mjs: where html_web's socket proxy may connect (tools/web/server.mjs, docs/design/browser.md section 8.1).
//
// The proxy is a TCP relay from the server's own network, so every connect() is checked here against the address it
// is actually about to connect to (after the client's getaddrinfo, never a name), which DNS rebinding cannot get around.
// By default only ports 80 and 443 of public unicast addresses are allowed; everything below is refused unless the
// operator passes --allow-private (addresses) or --allow-ports (ports).
//
// IPv4 refused: 0.0.0.0/8 (this network; 0.0.0.0 reaches the server itself on some systems), 10.0.0.0/8, 172.16.0.0/12,
// 192.168.0.0/16 (RFC 1918), 100.64.0.0/10 (CGNAT), 127.0.0.0/8 (loopback), 169.254.0.0/16 (link-local, including the
// cloud metadata service 169.254.169.254), 192.0.0.0/24 (IETF protocol assignments), 192.0.2.0/24, 198.51.100.0/24,
// 203.0.113.0/24 (documentation), 192.88.99.0/24 (6to4 relay anycast), 198.18.0.0/15 (benchmarking), 224.0.0.0/4
// (multicast), 240.0.0.0/4 (reserved, including the broadcast address 255.255.255.255).
// IPv6 refused: everything outside 2000::/3 (global unicast), which covers :: and ::1, fc00::/7 (unique local),
// fe80::/10 (link-local), fec0::/10 (site-local), ff00::/8 (multicast), 100::/64 (discard) and 64:ff9b:1::/48 (local
// NAT64), except that the IPv4 inside ::ffff:0:0/96 (IPv4-mapped), ::ffff:0:0:0/96 (IPv4-translated), ::/96
// (IPv4-compatible) and 64:ff9b::/96 (NAT64) is judged as IPv4; inside 2000::/3: 2001::/32 (Teredo, whose embedded
// addresses are obfuscated), 2001:10::/28 and 2001:20::/28 (ORCHID), 2001:db8::/32 and 3fff::/20 (documentation), and
// 2002::/16 (6to4) when its embedded IPv4 address is refused.
import { isIP, isIPv4, isIPv6 } from 'node:net';

const V4_BLOCKS = [
  ['0.0.0.0', 8, 'unspecified'], ['10.0.0.0', 8, 'private'], ['100.64.0.0', 10, 'cgnat'], ['127.0.0.0', 8, 'loopback'],
  ['169.254.0.0', 16, 'link-local'], ['172.16.0.0', 12, 'private'], ['192.0.0.0', 24, 'reserved'],
  ['192.0.2.0', 24, 'documentation'], ['192.88.99.0', 24, 'reserved'], ['192.168.0.0', 16, 'private'],
  ['198.18.0.0', 15, 'benchmarking'], ['198.51.100.0', 24, 'documentation'], ['203.0.113.0', 24, 'documentation'],
  ['224.0.0.0', 4, 'multicast'], ['240.0.0.0', 4, 'reserved'],
].map(([a, bits, why]) => ({ base: v4ToInt(a), mask: bits === 0 ? 0 : (~0 << (32 - bits)) >>> 0, why }));

function v4ToInt(s) {
  const p = s.split('.').map(Number);
  return ((p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]) >>> 0;
}

export function intToV4(n) {
  return [n >>> 24, (n >>> 16) & 255, (n >>> 8) & 255, n & 255].join('.');
}

// The 16 bytes of an IPv6 address (without a zone), or null.
export function parseIPv6(s) {
  const zone = s.indexOf('%');
  if (zone >= 0) s = s.slice(0, zone);
  if (!isIPv6(s)) return null;
  if (s.includes('.')) {  // an embedded dotted IPv4 tail becomes two groups
    const lastColon = s.lastIndexOf(':');
    const v4 = v4ToInt(s.slice(lastColon + 1));
    s = `${s.slice(0, lastColon + 1)}${(v4 >>> 16).toString(16)}:${(v4 & 0xffff).toString(16)}`;
  }
  let groups;
  if (s.includes('::')) {
    const [head, rest] = s.split('::');
    const h = head ? head.split(':') : [], r = rest ? rest.split(':') : [];
    groups = [...h, ...Array(8 - h.length - r.length).fill('0'), ...r];
  } else {
    groups = s.split(':');
  }
  const words = groups.map((g) => parseInt(g, 16));
  if (words.length !== 8 || words.some((w) => !(w >= 0 && w <= 0xffff))) return null;
  const out = Buffer.alloc(16);
  words.forEach((w, i) => out.writeUInt16BE(w, i * 2));
  return out;
}

// Eight groups, uncompressed (a valid literal for net.connect and for blockedReason).
export function formatIPv6(bytes) {
  const words = [];
  for (let i = 0; i < 16; i += 2) words.push(bytes.readUInt16BE(i).toString(16));
  return words.join(':');
}

function v4Reason(n) {
  for (const b of V4_BLOCKS) if (((n & b.mask) >>> 0) === b.base) return b.why;
  return null;
}

function v6Reason(b) {
  const zero = (from, to) => { for (let i = from; i < to; ++i) if (b[i]) return false; return true; };
  const v4At = (o) => b.readUInt32BE(o);
  const embedded = (o, what) => { const r = v4Reason(v4At(o)); return r ? `${what} ${intToV4(v4At(o))} (${r})` : null; };
  if (zero(0, 10) && b[10] === 0xff && b[11] === 0xff) return embedded(12, 'ipv4-mapped');
  if (zero(0, 8) && b[8] === 0xff && b[9] === 0xff && b[10] === 0 && b[11] === 0) return embedded(12, 'ipv4-translated');
  if (zero(0, 12)) {
    if (zero(12, 16)) return 'unspecified';
    if (zero(12, 15) && b[15] === 1) return 'loopback';
    return embedded(12, 'ipv4-compatible') || 'reserved';
  }
  if (b.readUInt32BE(0) === 0x0064ff9b && zero(4, 12)) return embedded(12, 'nat64');
  const top = b[0];
  if (top === 0xff) return 'multicast';
  if ((top & 0xfe) === 0xfc) return 'unique-local';
  if (top === 0xfe && (b[1] & 0xc0) === 0x80) return 'link-local';
  if (top === 0xfe && (b[1] & 0xc0) === 0xc0) return 'site-local';
  if ((top & 0xe0) !== 0x20) return 'not global unicast';
  const w0 = b.readUInt16BE(0), w1 = b.readUInt16BE(2);
  if (w0 === 0x2001 && w1 === 0x0000) return 'teredo';
  if (w0 === 0x2001 && (w1 & 0xfff0) === 0x0010) return 'reserved';
  if (w0 === 0x2001 && (w1 & 0xfff0) === 0x0020) return 'reserved';
  if (w0 === 0x2001 && w1 === 0x0db8) return 'documentation';
  if (w0 === 0x3fff && (w1 & 0xf000) === 0) return 'documentation';
  if (w0 === 0x2002) return embedded(2, '6to4');
  return null;
}

// Why `ip` (a literal IPv4 or IPv6 address, optionally with a zone) must not be connected to, or null for a public
// unicast address. Anything that does not parse is refused.
export function blockedReason(ip) {
  if (typeof ip !== 'string') return 'not an address';
  if (isIPv4(ip)) return v4Reason(v4ToInt(ip));
  const b = parseIPv6(ip);
  return b ? v6Reason(b) : 'not an address';
}

// "80,443", "8000-8100", "all" (or "any", "*") -> a predicate on port numbers. Port 0 is never allowed.
export function parsePorts(spec) {
  const text = String(spec).trim().toLowerCase();
  if (text === 'all' || text === 'any' || text === '*') return { test: (p) => p >= 1 && p <= 65535, text: 'all' };
  const ranges = [];
  for (const part of text.split(',').map((s) => s.trim()).filter(Boolean)) {
    const m = /^(\d{1,5})(?:-(\d{1,5}))?$/.exec(part);
    if (!m) throw new Error(`bad port list "${spec}" (want e.g. 80,443 or 8000-8100 or all)`);
    const lo = Number(m[1]), hi = Number(m[2] ?? m[1]);
    if (lo < 1 || hi > 65535 || lo > hi) throw new Error(`bad port range "${part}"`);
    ranges.push([lo, hi]);
  }
  if (!ranges.length) throw new Error('empty port list');
  return { test: (p) => ranges.some(([lo, hi]) => p >= lo && p <= hi), text: ranges.map(([a, b]) => (a === b ? `${a}` : `${a}-${b}`)).join(',') };
}

export class EgressPolicy {
  constructor({ allowPorts = '80,443', allowPrivate = false } = {}) {
    this.ports = parsePorts(allowPorts);
    this.allowPrivate = !!allowPrivate;
  }

  // null when connecting to ip:port is allowed, else the reason.
  check(ip, port) {
    if (!isIP(ip.replace(/%.*$/, ''))) return 'not an address';
    if (!this.ports.test(port)) return `port ${port} not allowed (--allow-ports ${this.ports.text})`;
    if (this.allowPrivate) return null;
    const why = blockedReason(ip);
    return why ? `${why} address` : null;
  }

  describe() {
    return `ports ${this.ports.text}; ${this.allowPrivate ? 'any address (--allow-private)' : 'public unicast addresses only'}`;
  }
}
