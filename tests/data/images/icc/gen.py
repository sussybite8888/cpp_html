#!/usr/bin/env python3
"""Regenerates the ICC fixtures in this directory (macOS only: uses sips and the ColorSync profiles).

cmyk_lattice.jpg is generated without sips. Every other image is 32x32 (the WebP ones 64x48): sixteen 8x8 patches of saturated, neutral and skin-like colors, each with a
horizontal ramp, so wide-gamut and gamma differences show everywhere. Profiles are embedded with `sips --embedProfile`
(pixel values kept, so the image looks wrong unless converted) or `sips --matchTo` (pixels converted into the profile).
"""
import os, struct, subprocess, sys, tempfile, zlib

PROFILES = '/System/Library/ColorSync/Profiles/'
HERE = os.path.dirname(os.path.abspath(__file__))
WEBP = os.path.join(HERE, '..', 'webp')

def chunk(t, d):
    return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)

def base_png(path):
    patches = [(255,0,0),(0,255,0),(0,0,255),(255,255,0),(0,255,255),(255,0,255),(255,128,0),(128,0,255),
               (0,0,0),(255,255,255),(128,128,128),(64,64,64),(200,100,50),(50,100,200),(90,180,90),(220,200,180)]
    rows = b''
    for y in range(32):
        r = bytearray([0])
        for x in range(32):
            f = 0.75 + 0.25 * ((x % 8) / 7.0)
            r += bytes(int(c * f) for c in patches[(y // 8) * 4 + x // 8])
        rows += bytes(r)
    ihdr = struct.pack('>IIBBBBB', 32, 32, 8, 2, 0, 0, 0)
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', ihdr) + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))

def sips(*args):
    subprocess.run(['sips', *args], check=True, stdout=subprocess.DEVNULL)

def wrap_webp(src, icc_path, dst):
    """Wraps a simple VP8/VP8L file into VP8X with an ICCP chunk (WebP container spec, extended format)."""
    d = open(src, 'rb').read()
    body = d[12:]  # chunks after "RIFF" size "WEBP"
    if body[:4] == b'VP8L':
        bits = struct.unpack('<I', body[9:13])[0]
        w, h = (bits & 0x3fff) + 1, ((bits >> 14) & 0x3fff) + 1
    else:  # "VP8 ": key frame header, 14-bit dimensions after the 3-byte start code
        w, h = struct.unpack('<HH', body[14:18]); w &= 0x3fff; h &= 0x3fff
    icc = open(icc_path, 'rb').read()
    pad = lambda b: b + (b'\0' if len(b) & 1 else b'')
    vp8x = b'VP8X' + struct.pack('<I', 10) + bytes([0x20, 0, 0, 0]) + struct.pack('<I', w - 1)[:3] + struct.pack('<I', h - 1)[:3]
    iccp = b'ICCP' + struct.pack('<I', len(icc)) + pad(icc)
    payload = b'WEBP' + vp8x + iccp + body
    open(dst, 'wb').write(b'RIFF' + struct.pack('<I', len(payload)) + payload)

class BitWriter:
    def __init__(self): self.out = bytearray(); self.acc = 0; self.n = 0
    def put(self, code, n):
        self.acc = (self.acc << n) | code; self.n += n
        while self.n >= 8:
            b = (self.acc >> (self.n - 8)) & 0xff; self.out.append(b)
            if b == 0xff: self.out.append(0)
            self.n -= 8
        self.acc &= (1 << self.n) - 1
    def flush(self):
        if self.n: self.put((1 << (8 - self.n)) - 1, 8 - self.n)

def cmyk_lattice_jpeg(icc):
    """128x128 Adobe CMYK JPEG (transform 0) of 16x16 flat 8x8 blocks: every combination of ink 0, 1/3, 2/3, 1 in
    C, M, Y, K (c slowest). Blocks are DC-only (quantizer 1, one-symbol AC table), so the samples decode exactly.
    Samples are stored inverted (255 = no ink) as in Adobe files."""
    levels = [0, 85, 170, 255]
    pts = [(c, m, y, k) for c in levels for m in levels for y in levels for k in levels]
    def seg(m, d): return b'\xff' + bytes([m]) + struct.pack('>H', len(d) + 2) + d
    out = b'\xff\xd8' + seg(0xee, b'Adobe\0d\0\0\0\0\0')
    chunks = [icc[i:i + 60000] for i in range(0, len(icc), 60000)]
    for i, c in enumerate(chunks): out += seg(0xe2, b'ICC_PROFILE\0' + bytes([i + 1, len(chunks)]) + c)
    out += seg(0xdb, b'\0' + bytes([1] * 64))
    out += seg(0xc0, b'\x08' + struct.pack('>HH', 128, 128) + b'\x04' + b''.join(bytes([i + 1, 0x11, 0]) for i in range(4)))
    out += seg(0xc4, b'\x00' + bytes([0, 0, 0, 12] + [0] * 12) + bytes(range(12)))  # DC: 12 symbols of 4 bits
    out += seg(0xc4, b'\x10' + bytes([1] + [0] * 15) + bytes([0]))                 # AC: only EOB, 1 bit
    out += seg(0xda, b'\x04' + b''.join(bytes([i + 1, 0x00]) for i in range(4)) + b'\x00\x3f\x00')
    bw = BitWriter(); pred = [0] * 4
    for pt in pts:
        for comp in range(4):
            dc = (255 - pt[comp] - 128) * 8; diff = dc - pred[comp]; pred[comp] = dc
            cat = abs(diff).bit_length()
            bw.put(cat, 4)
            if cat: bw.put(diff if diff > 0 else (diff - 1) & ((1 << cat) - 1), cat)
            bw.put(0, 1)
    bw.flush()
    return out + bytes(bw.out) + b'\xff\xd9'

def gray_gamma_profile(gamma):
    """A minimal ICC v2 Gray profile (kTRC is a one-entry curv = u8Fixed8 gamma), written by hand: Apple's
    'Generic Gray Gamma 2.2 Profile' carries an sRGB-shaped table, so it is useless as a non-sRGB gray fixture."""
    def tag_xyz(x, y, z): return b'XYZ \0\0\0\0' + b''.join(struct.pack('>i', round(v * 65536)) for v in (x, y, z))
    trc = b'curv\0\0\0\0' + struct.pack('>IH', 1, round(gamma * 256)) + b'\0\0'
    tags = [(b'wtpt', tag_xyz(0.9642, 1.0, 0.8249)), (b'kTRC', trc)]
    off = 128 + 4 + 12 * len(tags)
    table = struct.pack('>I', len(tags)); body = b''
    for sig, d in tags:
        table += sig + struct.pack('>II', off + len(body), len(d)); body += d
    illuminant = b''.join(struct.pack('>i', round(v * 65536)) for v in (0.9642, 1.0, 0.8249))
    hdr = struct.pack('>III', off + len(body), 0, 0x02400000) + b'mntr' + b'GRAY' + b'XYZ ' + b'\0' * 12 + b'acsp' + b'\0' * 28 + illuminant
    hdr += b'\0' * (128 - len(hdr))
    assert len(hdr) == 128, len(hdr)
    return hdr + table + body

def swap_icc_jpeg(data, profile):
    """Replaces the (single) APP2 ICC_PROFILE segment of a JPEG."""
    i = 2
    while i < len(data):
        m = data[i + 1]; n = struct.unpack('>H', data[i + 2:i + 4])[0]
        if m == 0xe2 and data[i + 4:i + 16] == b'ICC_PROFILE\0':
            payload = b'ICC_PROFILE\0\x01\x01' + profile
            return data[:i] + b'\xff\xe2' + struct.pack('>H', len(payload) + 2) + payload + data[i + 2 + n:]
        i += 2 + n
    raise SystemExit('no APP2')

def swap_icc_png(data, profile):
    """Replaces the iCCP chunk of a PNG."""
    out = data[:8]; i = 8
    while i < len(data):
        n = struct.unpack('>I', data[i:i + 4])[0]; t = data[i + 4:i + 8]
        out += chunk(b'iCCP', b'icc\0\0' + zlib.compress(profile, 9)) if t == b'iCCP' else data[i:i + 12 + n]
        i += 12 + n
    return out

def main():
    tmp = tempfile.mkdtemp()
    base = os.path.join(tmp, 'base.png')
    base_png(base)
    jpg = ['-s', 'format', 'jpeg', '-s', 'formatOptions', '92']
    rgb = [('p3', 'Display P3.icc', 'embed'), ('adobergb', 'AdobeRGB1998.icc', 'match'),
           ('romm', 'ROMM RGB.icc', 'embed'), ('itu2020', 'ITU-2020.icc', 'embed'), ('srgb', 'sRGB Profile.icc', 'embed'),
           ('generic', 'Generic RGB Profile.icc', 'match')]
    for name, prof, how in rgb:
        flag = '--embedProfile' if how == 'embed' else '--matchTo'
        sips(flag, PROFILES + prof, base, '--out', os.path.join(HERE, name + '.png'))
        sips(flag, PROFILES + prof, *jpg, base, '--out', os.path.join(HERE, name + '.jpg'))
    gray = PROFILES + 'Generic Gray Gamma 2.2 Profile.icc'
    sips('--matchTo', gray, base, '--out', os.path.join(HERE, 'gray22.png'))
    sips('--matchTo', gray, *jpg, base, '--out', os.path.join(HERE, 'gray22.jpg'))
    # Gray with a real (non-sRGB) transfer curve: gamma 1.8. The pixels are gray22's, reinterpreted.
    g18 = gray_gamma_profile(1.8)
    for ext, swap in (('png', swap_icc_png), ('jpg', swap_icc_jpeg)):
        data = open(os.path.join(HERE, 'gray22.' + ext), 'rb').read()
        open(os.path.join(HERE, 'gray18.' + ext), 'wb').write(swap(data, g18))
    sips('--matchTo', PROFILES + 'Generic CMYK Profile.icc', *jpg, base, '--out', os.path.join(HERE, 'cmyk.jpg'))
    open(os.path.join(HERE, 'cmyk_lattice.jpg'), 'wb').write(cmyk_lattice_jpeg(open(PROFILES + 'Generic CMYK Profile.icc', 'rb').read()))
    wrap_webp(os.path.join(WEBP, 'll_photo_z0.webp'), PROFILES + 'Display P3.icc', os.path.join(HERE, 'p3_lossless.webp'))
    wrap_webp(os.path.join(WEBP, 'lossy_q75.webp'), PROFILES + 'AdobeRGB1998.icc', os.path.join(HERE, 'adobergb_lossy.webp'))

if __name__ == '__main__':
    sys.exit(main())
