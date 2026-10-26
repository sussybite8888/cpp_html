#!/usr/bin/env python3
"""Regenerates the binary test fonts of src/fonts/test/containers_color_test.cpp (data, not counted as code).

  PYTHONPATH=<dir containing the `brotli` module> python3 make_fonts.py [outdir]

Needs fontTools (>= 4.40) and Pillow. geist-latin.woff2 (SIL OFL 1.1, Vercel) is the real-world input produced by
Google's woff2 encoder; everything else is generated here from scratch (no third-party glyphs):
  geist-latin.woff            WOFF 1.0 of the same font (fontTools, zlib)
  geist-latin.expected.txt    independent oracle: per-table FNV-1a digests and normalized glyph digests computed from
                              fontTools' own WOFF2 decoder
  geist-collection.woff2      WOFF2 collection (3 faces: Geist, Geist Mono, Geist with another name table; the third
                              shares every table except `name`/`head` with the first)
  colr-test.ttf               COLR v0 + v1 paint graph test font (every paint format) with CPAL (light + dark palettes)
  bitmap-test.ttf             sbix strikes (png, dupe) + CBDT/CBLC (index formats 1-5, image formats 17/18/19)
  svg-test.ttf                `SVG ` table with a raw and a gzip document
"""
import gzip, io, os, struct, sys, zlib
from fontTools.ttLib import TTFont
from fontTools.ttLib.tables.DefaultTable import DefaultTable


def newTable(tag):  # raw table: fontTools' own sbix/CBDT/SVG objects would re-encode our hand-built bytes
    return DefaultTable(tag)

from fontTools.ttLib import woff2 as ftwoff2

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))


def fnv(data, h=0xCBF29CE484222325):
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def glyph_digest(font, name):
    """Normalized glyph record, mirrored by glyphDigest() in containers_color_test.cpp."""
    g = font['glyf'][name]
    out = bytearray()
    if g.numberOfContours == 0:
        return bytes([0])
    if g.isComposite():
        out += bytes([2]) + struct.pack('<4h', g.xMin, g.yMin, g.xMax, g.yMax) + struct.pack('<H', len(g.components))
        for c in g.components:
            out += struct.pack('<H', font.getGlyphID(c.glyphName))
        prog = g.program.getBytecode() if hasattr(g, 'program') else b''
        return bytes(out) + struct.pack('<H', len(prog))
    out += bytes([1]) + struct.pack('<h4h', g.numberOfContours, g.xMin, g.yMin, g.xMax, g.yMax)
    out += b''.join(struct.pack('<H', e) for e in g.endPtsOfContours)
    prog = g.program.getBytecode()
    out += struct.pack('<H', len(prog)) + prog
    for (x, y), f in zip(g.coordinates, g.flags):
        out += struct.pack('<hhB', x, y, f & 1)
    return bytes(out)


def expected_lines(path, label):
    f = TTFont(path)
    lines = [f'font {label}']
    for tag in sorted(f.reader.tables.keys()):
        if tag in ('glyf', 'loca'):
            continue
        data = f.reader[tag]
        if tag == 'head':  # checkSumAdjustment is recomputed by our decoder: compare with it zeroed
            data = data[:8] + b'\0\0\0\0' + data[12:]
        lines.append(f'table {tag!r} {len(data)} {fnv(data):016x}'.replace("'", ''))
    if 'glyf' in f:
        order = f.getGlyphOrder()
        h = 0xCBF29CE484222325
        for n in order:
            h = fnv(glyph_digest(f, n), h)
        lines.append(f'glyf {len(order)} {h:016x}')
    return lines


def woff_variants():
    src = os.path.join(OUT, 'geist-latin.woff2')
    f = TTFont(src, recalcTimestamp=False)
    f.flavor = 'woff'
    f.save(os.path.join(OUT, 'geist-latin.woff'))
    lines = expected_lines(src, 'geist-latin')
    mono = '/opt/homebrew/lib/node_modules/next/dist/next-devtools/server/font/geist-mono-latin.woff2'
    lines += expected_lines(mono, 'geist-mono-latin')  # face 1 of geist-collection.woff2
    open(os.path.join(OUT, 'geist-latin.expected.txt'), 'w').write('\n'.join(lines) + '\n')


# --- WOFF2 collection writer (spec section 4.2) -------------------------------------------------------------------
def base128(v):
    out = [v & 0x7F]
    v >>= 7
    while v:
        out.append(0x80 | (v & 0x7F))
        v >>= 7
    return bytes(reversed(out))


def u255(v):
    if v < 253:
        return bytes([v])
    if v < 506:
        return bytes([255, v - 253])
    if v < 759:
        return bytes([254, v - 506])
    return bytes([253]) + struct.pack('>H', v)


def split_woff2(blob):
    """Reads a plain WOFF2 file into [(tag, flags, origLength, transformLength|None, data)] + flavor."""
    import brotli
    flavor, = struct.unpack('>4xI', blob[:8])
    numTables, = struct.unpack('>H', blob[12:14])
    totalCompressed, = struct.unpack('>I', blob[20:24])
    pos = 48
    entries = []

    def rd128():
        nonlocal pos
        v = 0
        for _ in range(5):
            b = blob[pos]; pos += 1
            v = (v << 7) | (b & 0x7F)
            if not b & 0x80:
                return v
    for _ in range(numTables):
        flags = blob[pos]; pos += 1
        idx = flags & 0x3F
        if idx == 63:
            tag = blob[pos:pos + 4].decode('latin1'); pos += 4
        else:
            tag = ftwoff2.woff2KnownTags[idx]
        orig = rd128()
        tl = None
        ver = flags >> 6
        if (tag in ('glyf', 'loca') and ver == 0) or (tag == 'hmtx' and ver == 1):
            tl = rd128()
        entries.append([tag, flags, orig, tl, None])
    stream = brotli.decompress(blob[pos:pos + totalCompressed])
    at = 0
    for e in entries:
        n = e[3] if e[3] is not None else e[2]
        e[4] = stream[at:at + n]; at += n
    return flavor, entries


def write_collection(faces_woff2, path):
    import brotli
    unique = []  # (tag, flags, orig, tl, data)
    faces = []
    for blob in faces_woff2:
        flavor, entries = split_woff2(blob)
        idxs = []
        for e in entries:
            key = (e[0], e[1], e[2], e[3], e[4])
            if key not in unique:
                unique.append(key)
            idxs.append(unique.index(key))
        faces.append((flavor, idxs))
    directory = b''
    stream = b''
    for tag, flags, orig, tl, data in unique:
        directory += bytes([flags]) + (tag.encode('latin1') if flags & 0x3F == 63 else b'') + base128(orig) + (base128(tl) if tl is not None else b'')
        stream += data
    coll = struct.pack('>I', 0x00010000) + u255(len(faces))
    for flavor, idxs in faces:
        coll += u255(len(idxs)) + struct.pack('>I', flavor) + b''.join(u255(i) for i in idxs)
    comp = brotli.compress(stream, mode=brotli.MODE_FONT)
    body = directory + coll + comp
    body += b'\0' * (-len(body) % 4)
    header_len = 48
    total = header_len + len(body)
    hdr = struct.pack('>4sIIHHIIHHIIIII', b'wOF2', 0x74746366, total, len(unique), 0, 0, len(comp), 1, 0, 0, 0, 0, 0, 0)
    open(path, 'wb').write(hdr + body)


def collection():
    import brotli
    a = TTFont(os.path.join(OUT, 'geist-latin.woff2'), recalcTimestamp=False)
    mono_path = '/opt/homebrew/lib/node_modules/next/dist/next-devtools/server/font/geist-mono-latin.woff2'
    b = TTFont(mono_path, recalcTimestamp=False)
    c = TTFont(os.path.join(OUT, 'geist-latin.woff2'), recalcTimestamp=False)
    for rec in c['name'].names:
        if rec.nameID == 1:
            rec.string = 'Geist Alt'
    blobs = []
    for font in (a, b, c):
        buf = io.BytesIO()
        font.flavor = 'woff2'
        font.save(buf)
        blobs.append(buf.getvalue())
    write_collection(blobs, os.path.join(OUT, 'geist-collection.woff2'))



# --- COLR test font ------------------------------------------------------------------------------------------------
def _glyphs():
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    def poly(pts):
        p = TTGlyphPen(None)
        p.moveTo(pts[0])
        for q in pts[1:]:
            p.lineTo(q)
        p.closePath()
        return p.glyph()
    def circle():
        p = TTGlyphPen(None)
        cx = cy = 500; r = 400
        k = 0.5523 * r
        # eight quadratic segments approximated by on-curve quarter points and off-curve corners
        pts = []
        import math
        n = 8
        for i in range(n):
            a0 = 2 * math.pi * i / n
            a1 = 2 * math.pi * (i + 1) / n
            am = (a0 + a1) / 2
            rm = r / math.cos(math.pi / n)
            pts.append(((cx + r * math.cos(a0), cy + r * math.sin(a0)), (cx + rm * math.cos(am), cy + rm * math.sin(am))))
        p.moveTo(tuple(round(v) for v in pts[0][0]))
        for i in range(n):
            ctrl = tuple(round(v) for v in pts[i][1])
            end = tuple(round(v) for v in pts[(i + 1) % n][0])
            p.qCurveTo(ctrl, end)
        p.closePath()
        return p.glyph()
    empty = TTGlyphPen(None).glyph()
    return {
        '.notdef': empty,
        'sq': poly([(100, 100), (100, 900), (900, 900), (900, 100)]),
        'circ': circle(),
        'tri': poly([(100, 100), (500, 900), (900, 100)]),
        'bar': poly([(100, 400), (100, 600), (900, 600), (900, 400)]),
        'dot': poly([(400, 400), (400, 600), (600, 600), (600, 400)]),
    }


def _xmin(glyph):
    glyph.recalcBounds(None)
    return getattr(glyph, 'xMin', 0) if glyph.numberOfContours else 0


def _base_font(extra_glyphs, cmap, upem=1000):
    from fontTools.fontBuilder import FontBuilder
    glyphs = _glyphs()
    glyphs.update(extra_glyphs)
    order = list(glyphs.keys())
    fb = FontBuilder(upem, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap(cmap)
    fb.setupGlyf(glyphs)
    # lsb must equal glyf xMin: FreeType shifts a glyph so that its left edge sits at lsb, other engines do not
    fb.setupHorizontalMetrics({n: (1000, _xmin(glyphs[n])) for n in order})
    fb.setupHorizontalHeader(ascent=900, descent=-200)
    fb.setupNameTable({'familyName': 'CppHtmlTest', 'styleName': 'Regular'})
    fb.setupOS2(sTypoAscender=900, sTypoDescender=-200, usWinAscent=900, usWinDescent=200)
    fb.setupPost()
    return fb, order


def colr_font():
    from fontTools.colorLib.builder import buildCOLR, buildCPAL
    from fontTools.ttLib.tables.otTables import PaintFormat as P, CompositeMode as M, ExtendMode as E

    def solid(i, a=1.0): return {'Format': P.PaintSolid, 'PaletteIndex': i, 'Alpha': a}
    def glyph(name, paint): return {'Format': P.PaintGlyph, 'Glyph': name, 'Paint': paint}
    def line(stops, ext=E.PAD): return {'ColorStop': [{'StopOffset': o, 'PaletteIndex': i, 'Alpha': 1.0} for o, i in stops], 'Extend': ext}
    def linear(stops, ext=E.PAD, p=(100, 100, 900, 100, 100, 900)):
        return {'Format': P.PaintLinearGradient, 'ColorLine': line(stops, ext), 'x0': p[0], 'y0': p[1], 'x1': p[2], 'y1': p[3], 'x2': p[4], 'y2': p[5]}
    def radial(stops, c0, r0, c1, r1, ext=E.PAD):
        return {'Format': P.PaintRadialGradient, 'ColorLine': line(stops, ext), 'x0': c0[0], 'y0': c0[1], 'r0': r0, 'x1': c1[0], 'y1': c1[1], 'r1': r1}
    def sweep(stops, c, a0, a1, ext=E.PAD):
        return {'Format': P.PaintSweepGradient, 'ColorLine': line(stops, ext), 'centerX': c[0], 'centerY': c[1], 'startAngle': a0, 'endAngle': a1}
    RGB = [0, 1, 2]  # red, green, blue indices below

    names = {}
    paints = {}
    def add(ch, paint):
        name = 'g_' + ch
        names[name] = ord(ch)
        paints[name] = paint
    paints_v0 = {'g_A': [('sq', 0), ('circ', 2)]}
    names['g_A'] = ord('A')
    add('B', glyph('sq', solid(0)))
    add('C', glyph('sq', linear([(0, 0), (1, 2)])))
    add('D', glyph('sq', linear([(0, 0), (0.25, 2)], E.REPEAT)))
    add('E', glyph('sq', linear([(0, 0), (0.25, 2)], E.REFLECT)))
    add('F', glyph('circ', radial([(0, 3), (1, 1)], (500, 500), 0, (500, 500), 400)))
    add('G', glyph('sq', radial([(0, 3), (0.5, 1), (1, 2)], (300, 500), 50, (600, 500), 300)))
    add('H', glyph('circ', sweep([(0, 0), (0.5, 3), (1, 2)], (500, 500), 45, 315)))
    add('I', {'Format': P.PaintTransform, 'Paint': glyph('bar', solid(2)), 'Transform': (0.5, 0.0, 0.0, 1.0, 250.0, 0.0)})
    add('J', {'Format': P.PaintTranslate, 'Paint': glyph('sq', solid(1)), 'dx': 100, 'dy': -100})
    add('K', {'Format': P.PaintScale, 'Paint': glyph('sq', solid(0)), 'scaleX': 0.5, 'scaleY': 1.0})
    add('L', {'Format': P.PaintScaleAroundCenter, 'Paint': glyph('sq', solid(2)), 'scaleX': 0.5, 'scaleY': 0.75, 'centerX': 100, 'centerY': 100})
    add('M', {'Format': P.PaintRotateAroundCenter, 'Paint': glyph('bar', linear([(0, 0), (1, 2)])), 'angle': 30, 'centerX': 500, 'centerY': 500})
    add('N', {'Format': P.PaintSkew, 'Paint': glyph('sq', solid(1)), 'xSkewAngle': 20, 'ySkewAngle': 0})
    add('O', {'Format': P.PaintSkewAroundCenter, 'Paint': glyph('sq', solid(0)), 'xSkewAngle': 0, 'ySkewAngle': 15, 'centerX': 500, 'centerY': 500})
    add('P', {'Format': P.PaintComposite, 'SourcePaint': glyph('circ', solid(2)), 'CompositeMode': M.SRC_IN, 'BackdropPaint': glyph('sq', solid(0))})
    add('Q', {'Format': P.PaintComposite, 'SourcePaint': glyph('circ', solid(2)), 'CompositeMode': M.DEST_OUT, 'BackdropPaint': glyph('sq', solid(0))})
    add('R', {'Format': P.PaintComposite, 'SourcePaint': glyph('tri', solid(3)), 'CompositeMode': M.MULTIPLY, 'BackdropPaint': glyph('sq', linear([(0, 0), (1, 2)]))})
    add('S', {'Format': P.PaintComposite, 'SourcePaint': glyph('circ', solid(2)), 'CompositeMode': M.XOR, 'BackdropPaint': glyph('sq', solid(0))})
    add('T', {'Format': P.PaintComposite, 'SourcePaint': glyph('tri', solid(2, 0.5)), 'CompositeMode': M.SCREEN, 'BackdropPaint': glyph('sq', solid(0))})
    add('U', {'Format': P.PaintColrLayers, 'Layers': [glyph('sq', solid(2)), glyph('tri', solid(0, 0.5))]})
    add('V', {'Format': P.PaintColrGlyph, 'Glyph': 'g_B'})
    add('W', glyph('sq', solid(0xFFFF)))
    add('X', solid(1))
    add('Y', linear([(0, 3), (1, 2)], p=(200, 200, 800, 200, 200, 800)))
    clips = {'g_X': (200, 200, 800, 800), 'g_Y': (200, 200, 800, 800)}
    order = ['g_' + chr(c) for c in range(ord('A'), ord('Z') + 1) if 'g_' + chr(c) in names]
    glyph_objs = {n: _glyphs()['.notdef'] for n in order}
    cmap = {cp: n for n, cp in names.items()}
    fb, glyph_order = _base_font(glyph_objs, cmap)
    glyph_map = {n: i for i, n in enumerate(glyph_order)}
    all_paints = dict(paints)
    all_paints.update(paints_v0)
    colr = buildCOLR(all_paints, glyphMap=glyph_map, clipBoxes=clips)
    palettes = [
        [(0.89, 0.18, 0.18, 1.0), (0.18, 0.7, 0.25, 1.0), (0.15, 0.3, 0.9, 1.0), (1.0, 0.85, 0.1, 1.0), (0, 0, 0, 0.5), (1, 1, 1, 1)],
        [(1.0, 0.5, 0.5, 1.0), (0.4, 0.9, 0.5, 1.0), (0.5, 0.6, 1.0, 1.0), (1.0, 0.95, 0.4, 1.0), (1, 1, 1, 0.5), (0, 0, 0, 1)],
    ]
    cpal = buildCPAL(palettes, paletteTypes=[1, 2])
    font = fb.font
    font['COLR'] = colr
    font['CPAL'] = cpal
    font.save(os.path.join(OUT, 'colr-test.ttf'))
    glyph_ids = {n: glyph_map[n] for n in glyph_order}
    open(os.path.join(OUT, 'colr-test.glyphs.txt'), 'w').write(''.join(f'{n} {i} {names.get(n, 0)}\n' for n, i in glyph_ids.items()))


# --- variable COLR v1 test font (PaintVar* formats, VarColorLine, var ClipBox, VarStore + DeltaSetIndexMap) -------------
def colr_var_font():
    from fontTools.colorLib.builder import buildCOLR, buildCPAL
    from fontTools.ttLib.tables.otTables import PaintFormat as P, ExtendMode as E
    from fontTools.varLib import builder as vb
    from fontTools.ttLib.tables._f_v_a_r import Axis

    deltas = []  # one delta per variation index, applied at the single region VARX = 1

    def var(*vals):
        """Reserves consecutive variation indices; returns the VarIndexBase."""
        base = len(deltas)
        deltas.extend(vals)
        return base

    def solid(i, a=1.0): return {'Format': P.PaintSolid, 'PaletteIndex': i, 'Alpha': a}
    def glyph(name, paint): return {'Format': P.PaintGlyph, 'Glyph': name, 'Paint': paint}
    def stop(o, i, a=1.0): return {'StopOffset': o, 'PaletteIndex': i, 'Alpha': a}
    paints, names, clips = {}, {}, {}
    def add(ch, paint, clip=None):
        n = 'v_' + ch
        names[n] = ord(ch)
        paints[n] = paint
        if clip:
            clips[n] = clip

    # A: alpha 1.0 -> 0.5 (F2DOT14 delta -8192)
    add('A', glyph('sq', {'Format': P.PaintVarSolid, 'PaletteIndex': 0, 'Alpha': 1.0, 'VarIndexBase': var(-8192)}))
    # B: translate (+200, -100) font units
    add('B', {'Format': P.PaintVarTranslate, 'Paint': glyph('sq', solid(1)), 'dx': 0, 'dy': 0, 'VarIndexBase': var(200, -100)})
    # C: rotate around center, angle +0.25 half-turns (45 deg), center moves by (+100, 0)
    add('C', {'Format': P.PaintVarRotateAroundCenter, 'Paint': glyph('bar', solid(2)), 'angle': 0.0, 'centerX': 400, 'centerY': 500,
              'VarIndexBase': var(4096, 100, 0)})
    # D: linear gradient: x1 shrinks by 400, stop 1 offset 1.0 -> 0.5, stop 0 alpha 1 -> 0.5
    cl = {'Extend': E.PAD, 'ColorStop': [
        {'StopOffset': 0.0, 'PaletteIndex': 0, 'Alpha': 1.0, 'VarIndexBase': var(0, -8192)},
        {'StopOffset': 1.0, 'PaletteIndex': 2, 'Alpha': 1.0, 'VarIndexBase': var(-8192, 0)}]}
    add('D', glyph('sq', {'Format': P.PaintVarLinearGradient, 'ColorLine': cl, 'x0': 100, 'y0': 100, 'x1': 900, 'y1': 100, 'x2': 100, 'y2': 900,
                           'VarIndexBase': var(0, 0, -400, 0, 0, 0)}))
    # E: sweep: center moves (-100, 0); start angle +0.25 half turns
    cl2 = {'Extend': E.PAD, 'ColorStop': [stop(0.0, 0), stop(0.5, 3), stop(1.0, 2)]}
    cl2v = {'Extend': E.PAD, 'ColorStop': [dict(s, VarIndexBase=0xFFFFFFFF) for s in cl2['ColorStop']]}
    add('E', glyph('circ', {'Format': P.PaintVarSweepGradient, 'ColorLine': cl2v, 'centerX': 500, 'centerY': 500, 'startAngle': 45, 'endAngle': 315,
                             'VarIndexBase': var(-1600, 0, 4096, 0)}))
    # F: scale around center (sx 1 -> 0.5, sy 1 -> 0.75), center (100,100) -> (200, 100)
    add('F', {'Format': P.PaintVarScaleAroundCenter, 'Paint': glyph('sq', solid(0)), 'scaleX': 1.0, 'scaleY': 1.0, 'centerX': 100, 'centerY': 100,
              'VarIndexBase': var(-8192, -4096, 100, 0)})
    # G: solid fill limited by a variable clip box (xMax 800 -> 500)
    clip_base = var(0, 0, -300, 0)
    add('G', solid(1), clip=(200, 200, 800, 800, clip_base))
    # H: radial: r1 400 -> 200 and c1 x 500 -> 700
    cl3 = {'Extend': E.PAD, 'ColorStop': [dict(stop(0.0, 3), VarIndexBase=0xFFFFFFFF), dict(stop(1.0, 1), VarIndexBase=0xFFFFFFFF)]}
    add('H', glyph('circ', {'Format': P.PaintVarRadialGradient, 'ColorLine': cl3, 'x0': 500, 'y0': 500, 'r0': 0, 'x1': 500, 'y1': 500, 'r1': 400,
                             'VarIndexBase': var(0, 0, 0, 200, 0, -200)}))
    # I: VarAffine2x3: xx 1 -> 0.5 (Fixed delta -32768), dx 0 -> +200
    add('I', {'Format': P.PaintVarTransform, 'Paint': glyph('sq', solid(2)),
              'Transform': {'xx': 1.0, 'yx': 0.0, 'xy': 0.0, 'yy': 1.0, 'dx': 0.0, 'dy': 0.0, 'VarIndexBase': var(-32768, 0, 0, 0, 200, 0)}})
    # J: skew x angle 0 -> 0.1 half turns (1638 raw), y 0
    add('J', {'Format': P.PaintVarSkew, 'Paint': glyph('sq', solid(0)), 'xSkewAngle': 0, 'ySkewAngle': 0, 'VarIndexBase': var(1638, 0)})
    # K: VarScale then VarScaleUniform then VarSkewAroundCenter chain
    add('K', {'Format': P.PaintVarScaleUniform, 'Paint': {'Format': P.PaintVarSkewAroundCenter, 'Paint': glyph('sq', solid(1)),
              'xSkewAngle': 0, 'ySkewAngle': 0, 'centerX': 500, 'centerY': 500, 'VarIndexBase': var(0, 1638, 0, 0)},
              'scale': 1.0, 'VarIndexBase': var(-4096)})
    # L: solid with an out-of-range VarIndexBase (no deltas) and 'no variation' marker
    add('L', glyph('sq', {'Format': P.PaintVarSolid, 'PaletteIndex': 2, 'Alpha': 0.75, 'VarIndexBase': 0xFFFFFFFF}))

    order_glyphs = {n: _glyphs()['.notdef'] for n in names}
    fb, glyph_order = _base_font(order_glyphs, {cp: n for n, cp in names.items()})
    glyph_map = {n: i for i, n in enumerate(glyph_order)}
    # Item variation store: one axis, one region (peak at VARX = 1), rows = variation indices.
    regions = vb.buildVarRegionList([{'VARX': (0.0, 1.0, 1.0)}], ['VARX'])
    data = vb.buildVarData([0], [[d] for d in deltas], optimize=False)
    store = vb.buildVarStore(regions, [data])
    colr = buildCOLR(paints, glyphMap=glyph_map, clipBoxes=clips, varStore=store)
    palettes = [[(0.89, 0.18, 0.18, 1.0), (0.18, 0.7, 0.25, 1.0), (0.15, 0.3, 0.9, 1.0), (1.0, 0.85, 0.1, 1.0)]]
    font = fb.font
    font['COLR'] = colr
    font['CPAL'] = buildCPAL(palettes)
    fvar = newfvar = __import__('fontTools.ttLib', fromlist=['newTable']).newTable('fvar')
    axis = Axis()
    axis.axisTag, axis.minValue, axis.defaultValue, axis.maxValue, axis.axisNameID = 'VARX', 0, 0, 1000, 256
    fvar.axes = [axis]
    fvar.instances = []
    font['fvar'] = fvar
    font['name'].setName('Variation', 256, 3, 1, 0x409)
    font.save(os.path.join(OUT, 'colr-var-test.ttf'))
    open(os.path.join(OUT, 'colr-var-test.glyphs.txt'), 'w').write(''.join(f'{n} {i} {names.get(n, 0)}\n' for n, i in glyph_map.items()))


# --- bitmap and SVG test fonts -------------------------------------------------------------------------------------
def png(w, h, seed, opaque=False):
    """Deterministic PNG whose pixel (x, y) is (seed + 8x, seed + 8y, 255 - seed, 255 or 128+x), so decoding is checkable."""
    from PIL import Image
    im = Image.new('RGBA', (w, h))
    for y in range(h):
        for x in range(w):
            im.putpixel((x, y), ((seed + 8 * x) & 255, (seed + 8 * y) & 255, 255 - seed, 255 if opaque else (128 + x) & 255))
    buf = io.BytesIO()
    im.save(buf, 'PNG', optimize=False)
    return buf.getvalue()


def simple_font(n_glyphs, cmap_start=ord('a')):
    names = ['.notdef'] + [f'b{i}' for i in range(1, n_glyphs)]
    g = _glyphs()
    glyphs = {names[0]: g['.notdef']}
    for n in names[1:]:
        glyphs[n] = g['sq']
    from fontTools.fontBuilder import FontBuilder
    fb = FontBuilder(1000, isTTF=True)
    fb.setupGlyphOrder(names)
    fb.setupCharacterMap({cmap_start + i: names[i + 1] for i in range(n_glyphs - 1)})
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics({n: (1000, _xmin(glyphs[n])) for n in names})
    fb.setupHorizontalHeader(ascent=900, descent=-200)
    fb.setupNameTable({'familyName': 'CppHtmlBitmap', 'styleName': 'Regular'})
    fb.setupOS2(sTypoAscender=900, sTypoDescender=-200, usWinAscent=900, usWinDescent=200)
    fb.setupPost()
    return fb.font


def sbix_font():
    font = simple_font(5)
    # strike: ppem -> {glyph id: (originX, originY, type, payload)}
    strikes = {
        20: {1: (1, 2, 'png ', png(8, 8, 10)), 2: (0, 0, 'png ', png(10, 8, 40))},
        40: {1: (2, 4, 'png ', png(16, 16, 10)), 2: (0, 0, 'dupe', struct.pack('>H', 1)), 3: (-3, -5, 'png ', png(12, 14, 90))},
        160: {1: (0, -20, 'png ', png(64, 64, 10, True))},
    }
    nglyphs = len(font.getGlyphOrder())
    out = struct.pack('>HHI', 1, 1, len(strikes))
    offsets = []
    body = b''
    base = 8 + 4 * len(strikes)
    for ppem, glyphs in strikes.items():
        offsets.append(base + len(body))
        recs = []
        for gid in range(nglyphs):
            g = glyphs.get(gid)
            recs.append(b'' if g is None else struct.pack('>hh4s', g[0], g[1], g[2].encode()) + g[3])
        pos = 4 + 4 * (nglyphs + 1)
        table = b''
        offs = []
        for r in recs:
            offs.append(pos + len(table))
            table += r
        offs.append(pos + len(table))
        body += struct.pack('>HH', ppem, 72) + b''.join(struct.pack('>I', o) for o in offs) + table
    out += b''.join(struct.pack('>I', o) for o in offsets) + body
    t = newTable('sbix')
    t.decompile(out, font)
    font['sbix'] = t
    font.save(os.path.join(OUT, 'bitmap-sbix.ttf'))


def cbdt_font():
    font = simple_font(5)
    cbdt = struct.pack('>HH', 3, 0)
    strikes = []  # (ppem, firstGlyph, lastGlyph, [subtables bytes])

    def small(w, h, bx, by, adv): return struct.pack('>BBbbB', h, w, bx, by, adv)
    def big(w, h, bx, by, adv): return struct.pack('>BBbbBbbB', h, w, bx, by, adv, 0, 0, adv)
    def image(fmt, payload, metrics): return (metrics if fmt != 19 else b'') + struct.pack('>I', len(payload)) + payload

    def subtable(index_format, image_format, first, entries, extra_const=None, big_metrics=None):
        """entries: list of (glyph id, image bytes); returns (subtable bytes, data appended to CBDT)."""
        nonlocal cbdt
        data_start = len(cbdt)
        datas = [e[1] for e in entries]
        if index_format in (2, 5):
            size = max(len(d) for d in datas)
            datas = [d + b'\0' * (size - len(d)) for d in datas]
        blob = b''.join(datas)
        cbdt += blob
        hdr = struct.pack('>HHI', index_format, image_format, data_start)
        offs, pos = [], 0
        for d in datas:
            offs.append(pos); pos += len(d)
        offs.append(pos)
        if index_format == 1:
            return hdr + b''.join(struct.pack('>I', o) for o in offs)
        if index_format == 3:
            return hdr + b''.join(struct.pack('>H', o) for o in offs) + (b'\0\0' if len(offs) % 2 else b'')
        if index_format == 2:
            return hdr + struct.pack('>I', size) + big_metrics
        if index_format == 4:
            pairs = b''.join(struct.pack('>HH', e[0], o) for e, o in zip(entries, offs[:-1])) + struct.pack('>HH', 0, offs[-1])
            return hdr + struct.pack('>I', len(entries)) + pairs
        if index_format == 5:
            return hdr + struct.pack('>I', size) + big_metrics + struct.pack('>I', len(entries)) + b''.join(struct.pack('>H', e[0]) for e in entries)

    # strike ppem 16: index format 1, image format 17, glyphs 1-2
    st = [(16, 1, 2, [(1, subtable(1, 17, 1, [(1, image(17, png(8, 8, 10), small(8, 8, 1, 7, 9))), (2, image(17, png(10, 8, 40), small(10, 8, 0, 6, 11)))]))])]
    # ppem 32: index format 3, image format 18, glyphs 1-3
    st.append((32, 1, 3, [(1, subtable(3, 18, 1, [(1, image(18, png(16, 16, 10), big(16, 16, 2, 14, 18))), (2, image(18, png(16, 16, 40), big(16, 16, 0, 12, 18))), (3, image(18, png(12, 14, 90), big(12, 14, -1, 13, 14)))]))]))
    # ppem 64: index format 2, image format 19, glyphs 1-2 (same size)
    bm = big(32, 32, 3, 30, 36)
    st.append((64, 1, 2, [(1, subtable(2, 19, 1, [(1, image(19, png(32, 32, 10), b'')), (2, image(19, png(32, 32, 40), b''))], big_metrics=bm))]))
    # ppem 96: index format 4, image format 17, glyph 4 only
    st.append((96, 4, 4, [(4, subtable(4, 17, 4, [(4, image(17, png(24, 20, 120), small(24, 20, 2, 18, 26)))]))]))
    # ppem 128: index format 5, image format 19, glyphs 2 and 4 (sparse)
    bm5 = big(40, 40, 4, 36, 44)
    st.append((128, 2, 4, [(2, subtable(5, 19, 2, [(2, image(19, png(40, 40, 40), b'')), (4, image(19, png(40, 40, 120), b''))], big_metrics=bm5))]))

    # CBLC: header + BitmapSize[] + per strike IndexSubTableArray + subtables
    sizes = b''
    arrays = b''
    base = 8 + 48 * len(st)
    for ppem, g0, g1, subs in st:
        arr_off = base + len(arrays)
        # one IndexSubTableArray entry per subtable; subtable follows the array
        arr = b''
        sub_blob = b''
        arr_len = 8 * len(subs)
        for first, sub in subs:
            arr += struct.pack('>HHI', first, g1 if len(subs) == 1 else first, arr_len + len(sub_blob))
            sub_blob += sub
        # fix lastGlyph when several glyphs share a subtable: they were given as g0..g1
        arr = b''
        sub_blob = b''
        for first, sub in subs:
            arr += struct.pack('>HHI', g0, g1, arr_len + len(sub_blob))
            sub_blob += sub
        arrays += arr + sub_blob
        line = struct.pack('>bbBbbbbbbbbb', 7, -2, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0)
        sizes += struct.pack('>IIII', arr_off, len(arr) + len(sub_blob), len(subs), 0) + line + line + struct.pack('>HHBBBb', g0, g1, ppem, ppem, 32, 1)
    cblc = struct.pack('>HHI', 3, 0, len(st)) + sizes + arrays
    for tag, data in (('CBLC', cblc), ('CBDT', cbdt)):
        t = newTable(tag)
        t.decompile(data, font)
        font[tag] = t
    font.save(os.path.join(OUT, 'bitmap-cbdt.ttf'))


def svg_font():
    font = simple_font(4)
    d1 = b'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 -1000 1000 1000"><g id="glyph1"><circle cx="500" cy="-500" r="400" fill="#c00"/></g></svg>'
    d2 = (b'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 -1000 1000 1000"><g id="glyph2"><rect x="100" y="-900" width="800" height="800" fill="#0a0"/></g>'
          b'<g id="glyph3"><path d="M100 -100 L500 -900 L900 -100 Z" fill="#00c"/></g></svg>')
    gz = gzip.compress(d2, mtime=0)
    list_off = 10
    docs = [(1, 1, d1), (2, 3, gz)]
    recs = b''
    pos = 2 + 12 * len(docs)
    body = b''
    for a, b, d in docs:
        recs += struct.pack('>HHII', a, b, pos + len(body), len(d))
        body += d
    table = struct.pack('>HII', 0, list_off, 0) + struct.pack('>H', len(docs)) + recs + body
    t = newTable('SVG ')
    t.decompile(table, font)
    font['SVG '] = t
    font.save(os.path.join(OUT, 'svg-test.ttf'))

# --- Chrome reference pages (rendered with: node tools/chrome/chrome_ref.mjs <page> -o <png> --width 500 --height 500) ----
def chrome_pages():
    def page(font, letters, extra=''):
        cells = ''.join(f'<div style="left:{(i % 5) * 100 + 10}px;top:{(i // 5) * 100}px">{c}</div>\n' for i, c in enumerate(letters))
        return f'''<!doctype html>
<meta charset="utf-8">
<style>
@font-face {{ font-family: CppHtmlTest; src: url({font}); }}
html, body {{ margin: 0; background: #fff; }}
div {{ position: absolute; width: 80px; height: 100px; font: 80px/100px CppHtmlTest; color: #000; white-space: pre; {extra} }}
</style>
<body>
{cells}</body>
'''
    open(os.path.join(OUT, 'colr-test.html'), 'w').write(page('colr-test.ttf', 'ABCDEFGHIJKLMNOPQRSTUVWXY'))
    for v in (0, 500, 1000):
        open(os.path.join(OUT, f'colr-var-test-{v}.html'), 'w').write(
            page('colr-var-test.ttf', 'ABCDEFGHIJKL', f"font-variation-settings: 'VARX' {v};"))


if __name__ == '__main__':
    what = sys.argv[2:] or ['woff', 'collection']
    if 'woff' in what:
        woff_variants()
    if 'collection' in what:
        collection()
    if 'colr' in what:
        colr_font()
    if 'pages' in what:
        chrome_pages()
    if 'colrvar' in what:
        colr_var_font()
    if 'bitmap' in what:
        sbix_font()
        cbdt_font()
        svg_font()
