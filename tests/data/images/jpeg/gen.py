#!/usr/bin/env python3
"""Regenerates the JPEG test set of codec-jpeg: the *.jpg inputs (libjpeg-turbo cjpeg / ImageMagick),
tests/probes/codec-jpeg/decode.html (lists them) and, with --chrome, Chrome's decode of every file (the probe
tests/probes/codec-jpeg/decode.js run by tools/chrome/chrome_ref.mjs) as the expected RGBA PNGs
(expected/<name>.png) that src/codec/test/jpeg_test.cpp compares against.

  python3 tests/data/images/jpeg/gen.py [--chrome]
"""
import base64, json, os, subprocess, sys, tempfile
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "../../../.."))
PROBE = os.path.join(ROOT, "tests/probes/codec-jpeg")


def source(w, h):
    """Smooth gradients, hard edges, a saturated stripe and some text: exercises DC, AC and chroma edges."""
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            px[x, y] = (x * 255 // max(w - 1, 1), y * 255 // max(h - 1, 1), (x * 7 + y * 5) % 256)
    if w < 8 or h < 8:
        return im
    d = ImageDraw.Draw(im)
    d.rectangle([w // 6, h // 5, w // 2, h // 2], fill=(250, 20, 20))
    d.ellipse([w // 2, h // 3, w - 3, h - 3], fill=(20, 40, 240), outline=(255, 255, 0))
    d.line([0, h - 1, w - 1, 0], fill=(0, 0, 0), width=1)
    d.text((2, h // 2), "Jp", fill=(255, 255, 255))
    return im


def noisy_source(w, h):
    import random
    rnd = random.Random(7)
    im = source(w, h)
    px = im.load()
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            px[x, y] = tuple(max(0, min(255, c + rnd.randint(-24, 24))) for c in (r, g, b))
    return im


def run(*args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def exif(data, orientation, little=False):
    if little:
        tiff = b"II\x2a\x00\x08\x00\x00\x00" + b"\x01\x00" + b"\x12\x01\x03\x00\x01\x00\x00\x00" + bytes([orientation, 0, 0, 0]) + b"\x00\x00\x00\x00"
    else:
        tiff = b"MM\x00\x2a\x00\x00\x00\x08" + b"\x00\x01" + b"\x01\x12\x00\x03\x00\x00\x00\x01" + bytes([0, orientation, 0, 0]) + b"\x00\x00\x00\x00"
    seg = b"Exif\x00\x00" + tiff
    app1 = b"\xff\xe1" + (len(seg) + 2).to_bytes(2, "big") + seg
    i = 2
    if data[2:4] == b"\xff\xe0":  # after JFIF
        i = 4 + int.from_bytes(data[4:6], "big")
    return data[:i] + app1 + data[i:]


def main():
    chrome = "--chrome" in sys.argv
    os.makedirs(PROBE, exist_ok=True)
    names = []
    tmp = tempfile.mkdtemp()
    for f in os.listdir(HERE):  # start from a clean slate: everything below is regenerated
        if f.endswith((".jpg", ".golden")):
            os.remove(os.path.join(HERE, f))
    if chrome:
        for f in os.listdir(os.path.join(HERE, "expected")) if os.path.isdir(os.path.join(HERE, "expected")) else []:
            os.remove(os.path.join(HERE, "expected", f))

    def src(w, h, noisy=False):
        p = os.path.join(tmp, f"src{w}x{h}{'n' if noisy else ''}.ppm")
        if not os.path.exists(p):
            (noisy_source if noisy else source)(w, h).save(p)
        return p

    def cj(name, w, h, *opts, q=75, noisy=False):
        run("cjpeg", "-quality", str(q), *opts, "-outfile", os.path.join(HERE, name + ".jpg"), src(w, h, noisy))
        names.append(name)

    W, H = 37, 29
    cj("gray_baseline", W, H, "-grayscale", "-baseline")
    cj("ycc444_baseline", W, H, "-sample", "1x1", "-baseline")
    cj("ycc420_baseline", W, H, "-baseline")
    cj("ycc422_baseline", W, H, "-sample", "2x1", "-baseline")
    cj("ycc440_baseline", W, H, "-sample", "1x2", "-baseline")
    cj("ycc411_baseline", W, H, "-sample", "4x1", "-baseline")
    cj("ycc410_baseline", W, H, "-sample", "4x2", "-baseline")
    cj("ycc_mixed_baseline", W, H, "-sample", "2x2,1x2,2x1", "-baseline")
    cj("ycc420_optimized", 64, 48, "-optimize", "-baseline")
    cj("ycc420_progressive", W, H, "-progressive")
    cj("ycc444_progressive", W, H, "-progressive", "-sample", "1x1")
    cj("ycc422_progressive", 50, 33, "-progressive", "-sample", "2x1")
    cj("gray_progressive", W, H, "-grayscale", "-progressive")
    cj("restart_mcus", 64, 48, "-restart", "3", "-baseline")
    cj("restart_rows", 64, 48, "-restart", "1B", "-baseline")
    cj("restart_progressive", 64, 48, "-restart", "2", "-progressive")
    cj("quality10", 64, 48, "-baseline", q=10)
    cj("quality100", 64, 48, "-baseline", q=100)
    cj("quality100_progressive", 64, 48, "-progressive", q=100)
    cj("rgb_adobe", W, H, "-rgb", "-baseline")
    cj("tiny_1x1", 1, 1, "-baseline")
    cj("tiny_2x2", 2, 2, "-baseline")
    cj("tiny_3x3", 3, 3, "-baseline")
    cj("exact_16x16", 16, 16, "-baseline")
    cj("wide_130x9", 130, 9, "-baseline")
    # Scan scripts: sequential with one scan per component, progressive with spectral selection only.
    scans = os.path.join(tmp, "scans")
    open(scans + "1.txt", "w").write("0: 0 63 0 0;\n1: 0 63 0 0;\n2: 0 63 0 0;\n")
    open(scans + "2.txt", "w").write("0 1 2: 0 0 0 0;\n0: 1 5 0 0;\n1: 1 63 0 0;\n2: 1 63 0 0;\n0: 6 63 0 0;\n")
    cj("noninterleaved_baseline", 50, 37, "-baseline", "-scans", scans + "1.txt")
    cj("spectral_progressive", 50, 37, "-scans", scans + "2.txt")
    cj("quality1_extended", 40, 40, "-quality", "1")  # 16-bit quantization tables (DQT precision 1, SOF1)
    # Motion-JPEG style stream without DHT segments: the Annex K tables are implied.
    d = open(os.path.join(HERE, "ycc420_baseline.jpg"), "rb").read()
    out, i = bytearray(d[:2]), 2
    while i < len(d):
        L = int.from_bytes(d[i + 2:i + 4], "big")
        if d[i + 1] != 0xC4:
            out += d[i:i + 2 + L]
        if d[i + 1] == 0xDA:
            out += d[i + 2 + L:]
            break
        i += 2 + L
    open(os.path.join(HERE, "no_dht.jpg"), "wb").write(out)
    names.append("no_dht")

    # CMYK (Adobe, inverted) through ImageMagick.
    cmyk = os.path.join(HERE, "cmyk_adobe.jpg")
    run("magick", src(48, 32), "-colorspace", "CMYK", "-quality", "85", "-sampling-factor", "1x1", cmyk)
    names.append("cmyk_adobe")
    run("magick", src(48, 32), "-colorspace", "CMYK", "-quality", "85", "-sampling-factor", "2x2", "-interlace", "Plane",
        os.path.join(HERE, "cmyk_progressive_420.jpg"))
    names.append("cmyk_progressive_420")
    d = bytearray(open(cmyk, "rb").read())  # Adobe transform 0 -> 2: the same bytes read as YCCK
    k = d.index(b"Adobe")
    d[k + 11] = 2
    open(os.path.join(HERE, "ycck_patched.jpg"), "wb").write(d)
    names.append("ycck_patched")
    # EXIF orientation tags 2..8 on the 4:2:0 baseline file.
    base = open(os.path.join(HERE, "ycc420_baseline.jpg"), "rb").read()
    for o in range(2, 9):
        open(os.path.join(HERE, f"exif_o{o}.jpg"), "wb").write(exif(base, o))
        names.append(f"exif_o{o}")
    for o in (6, 8):  # little-endian TIFF header
        open(os.path.join(HERE, f"exif_le_o{o}.jpg"), "wb").write(exif(base, o, True))
        names.append(f"exif_le_o{o}")
    for o in (0, 9):  # invalid values are ignored
        open(os.path.join(HERE, f"exif_bad_o{o}.jpg"), "wb").write(exif(base, o))
        names.append(f"exif_bad_o{o}")
    # Truncated files: Chrome keeps the complete iMCU rows of a sequential file (the rest stays transparent) and
    # the coefficients received so far of a progressive one.
    def trunc(name, src_name, cut):
        d = open(os.path.join(HERE, src_name + ".jpg"), "rb").read()
        n = int(len(d) * cut) if isinstance(cut, float) else len(d) - cut
        open(os.path.join(HERE, name + ".jpg"), "wb").write(d[:n])
        names.append(name)

    cj("noisy420", 64, 64, "-baseline", "-sample", "2x2", noisy=True)
    cj("noisy444", 64, 64, "-baseline", "-sample", "1x1", noisy=True)
    cj("noisy422", 64, 64, "-baseline", "-sample", "2x1", noisy=True)
    cj("noisygray", 64, 64, "-baseline", "-grayscale", noisy=True)
    cj("noisyrst", 64, 64, "-baseline", "-restart", "2", noisy=True)
    cj("noisyprog", 64, 64, "-progressive", noisy=True)
    for frac in (0.3, 0.6, 0.9):
        trunc("trunc_420_%d" % round(frac * 100), "noisy420", frac)
    trunc("trunc_444_50", "noisy444", 0.5)
    trunc("trunc_422_50", "noisy422", 0.5)
    trunc("trunc_gray_50", "noisygray", 0.5)
    trunc("trunc_rst_50", "noisyrst", 0.5)
    trunc("trunc_rst_80", "noisyrst", 0.8)
    trunc("trunc_noeoi", "noisy420", 2)       # complete data, EOI missing
    trunc("trunc_noeoi_8", "noisy420", 10)    # the last 8 bytes of entropy data missing too
    for frac in (0.1, 0.15, 0.2, 0.35, 0.5, 0.7, 0.9):
        trunc("trunc_prog_%d" % round(frac * 100), "noisyprog", frac)

    # Encoder goldens: libjpeg-turbo's output for the same pixels (quality 92 = toDataURL's default 0.92).
    for w, h, q in ((53, 41, 92), (17, 33, 50), (96, 40, 100), (1, 1, 92), (130, 70, 10)):
        noisy_source(w, h).save(os.path.join(HERE, f"encoder_{w}x{h}_q{q}.png"))
        run("cjpeg", "-quality", str(q), "-sample", "2x2", "-baseline", "-dct", "int",
            "-outfile", os.path.join(HERE, f"encoder_{w}x{h}_q{q}.golden"), src(w, h, True))

    with open(os.path.join(PROBE, "decode.html"), "w") as f:
        f.write("<!doctype html><meta charset=utf-8><title>jpeg decode probe</title>\n")
        for n in names:
            f.write(f'<img id="{n}" src="../../data/images/jpeg/{n}.jpg">\n')
    if chrome:
        out = os.path.join(tmp, "decode.chrome.json")  # 0.8 MB of base64: only the PNGs below are kept
        run("node", os.path.join(ROOT, "tools/chrome/chrome_ref.mjs"), "--probe", os.path.join(PROBE, "decode.js"), "--out", out)
        res = json.load(open(out))
        os.makedirs(os.path.join(HERE, "expected"), exist_ok=True)
        for n, r in res.items():
            if r is None:
                continue
            rgba = base64.b64decode(r["rgba"])
            Image.frombytes("RGBA", (r["w"], r["h"]), rgba).save(os.path.join(HERE, "expected", n + ".png"), optimize=True)


main()
