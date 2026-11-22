#!/usr/bin/env python3
"""Generates src/fonts/shaping/complex/complex_data.cpp (shaping-complex): the character data of the complex
shapers, derived the way HarfBuzz (Chrome's shaper) derives its tables:

  * Arabic joining types (UCD ArabicShaping.txt; HarfBuzz gen-arabic-table.py): one entry per change point,
    cp << 8 | type with U=0 L=1 R=2 D/C=3 ALAPH=4 DALATH_RISH=5 T=6 X=7 (unlisted: X).
  * The Arabic presentation-form shaping table and the fallback ligatures (UnicodeData.txt <initial> <medial>
    <final> <isolated> decompositions).
  * Indic/Khmer/Myanmar categories and positions (IndicSyllabicCategory.txt, IndicPositionalCategory.txt,
    Blocks.txt; HarfBuzz gen-indic-table.py): cp << 10 | category << 4 | position.
  * Universal Shaping Engine categories (Microsoft's USE spec, "Character classes"; HarfBuzz gen-use-table.py
    with the ms-use Additional overrides): cp << 8 | category.
  * Vowel constraints (ms-use IndicShapingInvalidCluster.txt; HarfBuzz gen-vowel-constraints.py).

usage: gen_complex_data.py <repo root> <input dir> > src/fonts/shaping/complex/complex_data.cpp

<input dir> holds ArabicShaping.txt, IndicSyllabicCategory.txt, IndicPositionalCategory.txt and Blocks.txt from
https://www.unicode.org/Public/18.0.0/ucd/ (the version of third_party/unicode) and IndicSyllabicCategory-Additional.txt,
IndicPositionalCategory-Additional.txt and IndicShapingInvalidCluster.txt from
https://raw.githubusercontent.com/harfbuzz/harfbuzz/14.1.0/src/ms-use/. Missing files are downloaded there."""
import os
import sys
import urllib.request

UCD = 'https://www.unicode.org/Public/18.0.0/ucd/'
MSUSE = 'https://raw.githubusercontent.com/harfbuzz/harfbuzz/14.1.0/src/ms-use/'


def fetch(folder, name, base):
    path = os.path.join(folder, name)
    if not os.path.exists(path):
        urllib.request.urlretrieve(base + name, path)
    return path


def entries(path, field=1):
    for line in open(path, encoding='utf-8'):
        line = line.split('#')[0].strip()
        if not line:
            continue
        f = [x.strip() for x in line.split(';')]
        if len(f) <= field:
            continue
        s, e = f[0].split('..') if '..' in f[0] else (f[0], f[0])
        yield int(s, 16), int(e, 16), f[field]


def property_map(path, field=1, rename=None):
    out = {}
    for s, e, v in entries(path, field):
        v = rename(v) if rename else v
        for u in range(s, e + 1):
            out[u] = v
    return out


def wrap(values, indent='    ', width=116):
    lines, cur = [], indent
    for v in values:
        piece = v + ','
        if len(cur) + len(piece) + 1 > width:
            lines.append(cur.rstrip())
            cur = indent
        cur += piece + ' '
    lines.append(cur.rstrip())
    return '\n'.join(lines)


def change_points(values, default, pack):
    """Packs a {cp: value} map into sorted change points: each starts a run of one value (`default` before the
    first and in gaps)."""
    points, prev = [], None
    for u in sorted(values):
        if prev is not None and u != prev + 1:
            points.append((prev + 1, default))
        points.append((u, values[u]))
        prev = u
    if prev is not None:
        points.append((prev + 1, default))
    out, last = [], default
    for u, v in points:
        if v != last:
            out.append(pack(u, v))
            last = v
    return out


root, folder = sys.argv[1], sys.argv[2]
os.makedirs(folder, exist_ok=True)
ucd = {n: fetch(folder, n, UCD) for n in ['ArabicShaping.txt', 'IndicSyllabicCategory.txt',
                                          'IndicPositionalCategory.txt', 'Blocks.txt']}
msuse = {n: fetch(folder, n, MSUSE) for n in ['IndicSyllabicCategory-Additional.txt',
                                              'IndicPositionalCategory-Additional.txt',
                                              'IndicShapingInvalidCluster.txt']}
vendored = os.path.join(root, 'third_party', 'unicode')

gc, decomposition = {}, {}
for line in open(os.path.join(vendored, 'UnicodeData.txt'), encoding='utf-8'):
    f = line.split(';')
    u = int(f[0], 16)
    gc[u] = f[2]
    if f[5].startswith('<'):
        decomposition[u] = f[5]
blocks = property_map(ucd['Blocks.txt'])
scripts = property_map(os.path.join(vendored, 'Scripts.txt'))
di = {u for s, e, v in entries(os.path.join(vendored, 'DerivedCoreProperties.txt'))
      if v == 'Default_Ignorable_Code_Point' for u in range(s, e + 1)}

# --- Arabic joining ----------------------------------------------------------------------------------------
JT = {'U': 0, 'L': 1, 'R': 2, 'D': 3, 'C': 3, 'T': 6}
joining = {}
for line in open(ucd['ArabicShaping.txt'], encoding='utf-8'):
    if line.startswith('#') or ';' not in line:
        continue
    f = [x.strip() for x in line.split(';')]
    joining[int(f[0], 16)] = 4 if f[3] == 'ALAPH' else 5 if f[3] == 'DALATH RISH' else JT[f[2]]
joining_out = change_points(joining, 7, lambda u, v: '0x%X' % (u << 8 | v))

# --- Arabic presentation forms (gen-arabic-table.py print_shaping_table) ----------------------------------
LIGATURES = {0xF2EE, 0xFC08, 0xFC0E, 0xFC12, 0xFC32, 0xFC3F, 0xFC40, 0xFC41, 0xFC42, 0xFC44, 0xFC4E, 0xFC5E, 0xFC60,
             0xFC61, 0xFC62, 0xFC6A, 0xFC6D, 0xFC6F, 0xFC70, 0xFC73, 0xFC75, 0xFC86, 0xFC8F, 0xFC91, 0xFC94, 0xFC9C,
             0xFC9D, 0xFC9E, 0xFC9F, 0xFCA1, 0xFCA2, 0xFCA3, 0xFCA4, 0xFCA8, 0xFCAA, 0xFCAC, 0xFCB0, 0xFCC9, 0xFCCA,
             0xFCCB, 0xFCCC, 0xFCCD, 0xFCCE, 0xFCCF, 0xFCD0, 0xFCD1, 0xFCD2, 0xFCD3, 0xFCD5, 0xFCDA, 0xFCDB, 0xFCDC,
             0xFCDD, 0xFD30, 0xFD88, 0xFEF5, 0xFEF6, 0xFEF7, 0xFEF8, 0xFEF9, 0xFEFA, 0xFEFB, 0xFEFC, 0xF201, 0xF211}
decomposition[0xF201] = '<isolated> 0644 0644 0647'  # HarfBuzz's PUA ligatures
decomposition[0xF211] = '<initial> 0644 0645 062C'
decomposition[0xF2EE] = '<isolated> 0020 064B 0651'
shapes, ligatures = {}, {}
for c in sorted(decomposition):
    items = decomposition[c].split(' ')
    shape, items = items[0][1:-1], tuple(int(x, 16) for x in items[1:])
    if shape not in ('initial', 'medial', 'isolated', 'final'):
        continue
    if len(items) != 1:
        if items[0] == 0x20:  # mark ligatures: space first, visual order
            items, shape = items[:0:-1], None
        if c in LIGATURES:
            ligatures.setdefault(items, {})[shape] = c
    else:
        shapes.setdefault(items[0], {})[shape] = c
first, last = min(shapes), max(shapes)
shaping = []
for u in range(first, last + 1):
    shaping += ['0x%X' % shapes.get(u, {}).get(s, 0) for s in ('initial', 'medial', 'final', 'isolated')]
FORMS2 = {'isolated': ('initial', 'final'), 'final': ('medial', 'final'), 'initial': ('initial', 'medial')}
FORMS3 = {'isolated': ('initial', 'medial', 'final'), 'final': ('medial', 'medial', 'final'),
          'initial': ('initial', 'medial', 'medial')}
liga2, liga3, ligamark = {}, {}, {}
for key, by_shape in ligatures.items():
    for shape, c in by_shape.items():
        if shape is None:
            ligamark.setdefault(key[0], []).append((key[1], c))
        elif len(key) == 2:
            a, b = FORMS2[shape]
            liga2.setdefault(shapes[key[0]][a], []).append((shapes[key[1]][b], c))
        else:
            a, b, d = FORMS3[shape]
            liga3.setdefault(shapes[key[0]][a], []).append((shapes[key[1]][b], shapes[key[2]][d], c))
flat2 = ['0x%X' % v for k in sorted(liga2) for comp, lig in liga2[k] for v in (k, comp, lig)]
flat3 = ['0x%X' % v for k in sorted(liga3) for b, d, lig in liga3[k] for v in (k, b, d, lig)]
flatm = ['0x%X' % v for k in sorted(ligamark) for comp, lig in ligamark[k] for v in (k, comp, lig)]

# --- Indic / Khmer / Myanmar (gen-indic-table.py) -------------------------------------------------------------
ALLOWED_SINGLES = [0x00A0, 0x25CC]
ALLOWED_BLOCKS = {'Basic Latin', 'Latin-1 Supplement', 'Devanagari', 'Bengali', 'Gurmukhi', 'Gujarati', 'Oriya',
                  'Tamil', 'Telugu', 'Kannada', 'Malayalam', 'Myanmar', 'Khmer', 'Vedic Extensions',
                  'General Punctuation', 'Superscripts and Subscripts', 'Devanagari Extended', 'Myanmar Extended-B',
                  'Myanmar Extended-A', 'Myanmar Extended-C'}
CAT = {'X': 0, 'C': 1, 'V': 2, 'N': 3, 'H': 4, 'ZWNJ': 5, 'ZWJ': 6, 'M': 7, 'SM': 8, 'A': 9, 'VD': 9,
       'PLACEHOLDER': 10, 'DOTTEDCIRCLE': 11, 'RS': 12, 'MPst': 13, 'Repha': 14, 'Ra': 15, 'CM': 16, 'Symbol': 17,
       'CS': 18, 'SMPst': 57, 'VAbv': 20, 'VBlw': 21, 'VPre': 22, 'VPst': 23, 'Robatic': 25, 'Xgroup': 26,
       'Ygroup': 27, 'IV': 2, 'DB': 3, 'GB': 10, 'As': 32, 'MH': 35, 'MR': 36, 'MW': 37, 'MY': 38, 'PT': 39,
       'VS': 40, 'ML': 41}
POS = {'START': 0, 'RA_TO_BECOME_REPH': 1, 'PRE_M': 2, 'PRE_C': 3, 'BASE_C': 4, 'AFTER_MAIN': 5, 'ABOVE_C': 6,
       'BEFORE_SUB': 7, 'BELOW_C': 8, 'AFTER_SUB': 9, 'BEFORE_POST': 10, 'POST_C': 11, 'AFTER_POST': 12, 'SMVD': 13,
       'END': 14}
category_map = {
    'Other': 'X', 'Avagraha': 'Symbol', 'Bindu': 'SM', 'Brahmi_Joining_Number': 'PLACEHOLDER',
    'Cantillation_Mark': 'A', 'Consonant': 'C', 'Consonant_Dead': 'C', 'Consonant_Final': 'CM',
    'Consonant_Head_Letter': 'C', 'Consonant_Initial_Postfixed': 'C', 'Consonant_Killer': 'M',
    'Consonant_Medial': 'CM', 'Consonant_Placeholder': 'PLACEHOLDER', 'Consonant_Preceding_Repha': 'Repha',
    'Consonant_Prefixed': 'X', 'Consonant_Subjoined': 'CM', 'Consonant_Succeeding_Repha': 'CM',
    'Consonant_With_Stacker': 'CS', 'Gemination_Mark': 'SM', 'Invisible_Stacker': 'H', 'Joiner': 'ZWJ',
    'Modifying_Letter': 'X', 'Non_Joiner': 'ZWNJ', 'Nukta': 'N', 'Number': 'PLACEHOLDER',
    'Number_Joiner': 'PLACEHOLDER', 'Pure_Killer': 'M', 'Register_Shifter': 'RS', 'Syllable_Modifier': 'SM',
    'Tone_Letter': 'X', 'Tone_Mark': 'N', 'Virama': 'H', 'Visarga': 'SM', 'Vowel': 'V', 'Vowel_Dependent': 'M',
    'Vowel_Independent': 'V', 'Reordering_Killer': 'X'}
position_map = {
    'Not_Applicable': 'END', 'Left': 'PRE_C', 'Top': 'ABOVE_C', 'Bottom': 'BELOW_C', 'Right': 'POST_C',
    'Bottom_And_Right': 'POST_C', 'Left_And_Right': 'POST_C', 'Top_And_Bottom': 'BELOW_C',
    'Top_And_Bottom_And_Left': 'BELOW_C', 'Top_And_Bottom_And_Right': 'POST_C', 'Top_And_Left': 'ABOVE_C',
    'Top_And_Left_And_Right': 'POST_C', 'Top_And_Right': 'POST_C', 'Overstruck': 'AFTER_MAIN',
    'Visual_order_left': 'PRE_M', 'Visual_Order_Left': 'PRE_M', 'Bottom_And_Left': 'BELOW_C'}
category_overrides = {
    **{u: 'VS' for u in range(0xFE00, 0xFE10)},
    0x2015: 'PLACEHOLDER', 0x2022: 'PLACEHOLDER', 0x25FB: 'PLACEHOLDER', 0x25FC: 'PLACEHOLDER',
    0x25FD: 'PLACEHOLDER', 0x25FE: 'PLACEHOLDER',
    0x0930: 'Ra', 0x09B0: 'Ra', 0x09F0: 'Ra', 0x0A30: 'Ra', 0x0AB0: 'Ra', 0x0B30: 'Ra', 0x0BB0: 'Ra', 0x0C30: 'Ra',
    0x0CB0: 'Ra', 0x0D30: 'Ra', 0x0953: 'SM', 0x0954: 'SM', 0x0A40: 'MPst', 0x0A72: 'C', 0x0A73: 'C', 0x1CF5: 'C',
    0x1CF6: 'C', **{u: 'A' for u in range(0x1CE2, 0x1CE9)}, 0x1CED: 'A',
    **{u: 'Symbol' for u in list(range(0xA8F2, 0xA8F8)) + list(range(0x1CE9, 0x1CED)) + list(range(0x1CEE, 0x1CF2))},
    0x0A51: 'M', 0x11301: 'SM', 0x11302: 'SM', 0x11303: 'SM', 0x1133B: 'N', 0x1133C: 'N', 0x0AFB: 'N', 0x0B55: 'N',
    0x09FC: 'PLACEHOLDER', 0x0C80: 'PLACEHOLDER', 0x0D04: 'PLACEHOLDER', 0x25CC: 'DOTTEDCIRCLE',
    0x179A: 'Ra', 0x17CC: 'Robatic', 0x17C9: 'Robatic', 0x17CA: 'Robatic',
    **{u: 'Xgroup' for u in (0x17C6, 0x17CB, 0x17CD, 0x17CE, 0x17CF, 0x17D0, 0x17D1)},
    **{u: 'Ygroup' for u in (0x17C7, 0x17C8, 0x17DD, 0x17D3)}, 0x17D9: 'PLACEHOLDER',
    0x104E: 'C', 0x1004: 'Ra', 0x101B: 'Ra', 0x105A: 'Ra', 0x1032: 'A', 0x1036: 'A', 0x103A: 'As', 0x103E: 'MH',
    0x1060: 'ML', 0x103C: 'MR', 0x103D: 'MW', 0x1082: 'MW', 0x103B: 'MY', 0x105E: 'MY', 0x105F: 'MY',
    **{u: 'PT' for u in (0x1063, 0x1064, 0x1069, 0x106A, 0x106B, 0x106C, 0x106D, 0xAA7B)},
    **{u: 'SM' for u in (0x1038, 0x1087, 0x1088, 0x1089, 0x108A, 0x108B, 0x108C, 0x108D, 0x108F, 0x109A, 0x109B,
                         0x109C)}, 0x104A: 'PLACEHOLDER'}
position_overrides = {0x0A51: 'BELOW_C', 0x0B01: 'BEFORE_SUB'}


def matra_pos(u, pos, block):
    if pos == 'PRE_C':
        return 'PRE_M'
    table = {  # (right, top, bottom) per block; Telugu and Kannada split by code point
        'Devanagari': ('AFTER_SUB', 'AFTER_SUB', 'AFTER_SUB'), 'Bengali': ('AFTER_POST', 'AFTER_SUB', 'AFTER_SUB'),
        'Gurmukhi': ('AFTER_POST', 'AFTER_POST', 'AFTER_POST'), 'Gujarati': ('AFTER_POST', 'AFTER_SUB', 'AFTER_POST'),
        'Oriya': ('AFTER_POST', 'AFTER_MAIN', 'AFTER_SUB'), 'Tamil': ('AFTER_POST', 'AFTER_SUB', 'AFTER_POST'),
        'Telugu': ('BEFORE_SUB' if u <= 0x0C42 else 'AFTER_SUB', 'BEFORE_SUB', 'BEFORE_SUB'),
        'Kannada': ('BEFORE_SUB' if u < 0x0CC3 or u > 0x0CD6 else 'AFTER_SUB', 'BEFORE_SUB', 'BEFORE_SUB'),
        'Malayalam': ('AFTER_POST', 'AFTER_SUB', 'AFTER_POST')}
    right, top, bottom = table.get(block, ('AFTER_SUB', 'AFTER_SUB', 'AFTER_SUB'))
    return {'POST_C': right, 'ABOVE_C': top, 'BELOW_C': bottom}[pos]


isc = property_map(ucd['IndicSyllabicCategory.txt'])
ipc = property_map(ucd['IndicPositionalCategory.txt'])
indic = {}
for u in sorted(set(isc) | set(ipc)):
    block = blocks.get(u, 'No_Block')
    if u not in ALLOWED_SINGLES and block not in ALLOWED_BLOCKS:
        continue
    cat, pos = category_map[isc.get(u, 'Other')], ipc.get(u, 'Not_Applicable')
    if cat == 'SM' and pos == 'Not_Applicable':
        cat = 'SMPst'
    indic[u] = [cat, position_map[pos], block]
for u, cat in category_overrides.items():
    indic[u] = [cat, indic[u][1] if u in indic else 'END', blocks.get(u, 'No_Block')]
for u, v in indic.items():
    cat, pos, block = v
    if cat not in ('CM', 'SM', 'RS', 'H', 'M', 'MPst'):
        pos = 'END'
    if cat in ('C', 'CS', 'Ra', 'CM', 'V', 'PLACEHOLDER', 'DOTTEDCIRCLE'):
        pos = 'BASE_C'
    elif cat in ('M', 'MPst'):
        if block.startswith('Khmer') or block.startswith('Myanmar'):
            cat = {'PRE_C': 'VPre', 'ABOVE_C': 'VAbv', 'BELOW_C': 'VBlw', 'POST_C': 'VPst'}[pos]
        else:
            pos = matra_pos(u, pos, block)
    elif cat in ('SM', 'SMPst', 'VD', 'A', 'Symbol'):
        pos = 'SMVD'
    v[0], v[1] = cat, pos
for u, pos in position_overrides.items():
    indic[u][1] = pos
indic_values = {u: (CAT[c], POS[p]) for u, (c, p, b) in indic.items()}
indic_out = change_points(indic_values, (0, POS['END']), lambda u, v: '0x%X' % (u << 10 | v[0] << 4 | v[1]))

# --- USE (gen-use-table.py) ---------------------------------------------------------------------------------
USE = {'O': 0, 'B': 1, 'N': 4, 'GB': 5, 'CGJ': 6, 'SUB': 11, 'H': 12, 'HN': 13, 'ZWNJ': 14, 'WJ': 16, 'R': 18,
       'CS': 43, 'IS': 44, 'Sk': 48, 'G': 49, 'J': 50, 'SB': 51, 'SE': 52, 'HVM': 53, 'HM': 54, 'HR': 55, 'RK': 56,
       'FAbv': 24, 'FBlw': 25, 'FPst': 26, 'MAbv': 27, 'MBlw': 28, 'MPst': 29, 'MPre': 30, 'CMAbv': 31,
       'CMBlw': 32, 'VAbv': 33, 'VBlw': 34, 'VPst': 35, 'VPre': 22, 'VMAbv': 37, 'VMBlw': 38, 'VMPst': 39,
       'VMPre': 23, 'SMAbv': 41, 'SMBlw': 42, 'FMAbv': 45, 'FMBlw': 46, 'FMPst': 47}
DISABLED_SCRIPTS = {'Arabic', 'Lao', 'Samaritan', 'Syriac', 'Thai'}
use_isc = dict(isc)
use_ipc = dict(ipc)
for s, e, v in entries(msuse['IndicSyllabicCategory-Additional.txt']):
    for u in range(s, e + 1):
        use_isc[u] = 'Syllable_Modifier' if v == 'Consonant_Final_Modifier' else v
for s, e, v in entries(msuse['IndicPositionalCategory-Additional.txt']):
    for u in range(s, e + 1):
        use_ipc[u] = 'Not_Applicable' if v == 'NA' else v
ajt = {}
for line in open(ucd['ArabicShaping.txt'], encoding='utf-8'):
    if not line.startswith('#') and ';' in line:
        f = [x.strip() for x in line.split(';')]
        ajt[int(f[0], 16)] = 'jt_' + f[2]
WJ_EXCEPT = {0x115F, 0x1160, 0x3164, 0xFFA0, 0x1BCA0, 0x1BCA1, 0x1BCA2, 0x1BCA3}


def use_category(U, UISC, UIPC, AJT, UDI, UGC):
    if 0x1CE2 <= U <= 0x1CE8:
        UISC = 'Cantillation_Mark'
    if 0x0F18 <= U <= 0x0F19 or 0x0F3E <= U <= 0x0F3F:
        UISC = 'Vowel_Dependent'
    if U == 0x1CED:
        UISC = 'Tone_Mark'
    base = (UISC in ('Number', 'Consonant', 'Consonant_Head_Letter', 'Tone_Letter', 'Vowel_Independent') or
            AJT in ('jt_C', 'jt_D', 'jt_L', 'jt_R') and UISC != 'Joiner' or
            UGC == 'Lo' and UISC in ('Avagraha', 'Bindu', 'Consonant_Final', 'Consonant_Medial',
                                     'Consonant_Subjoined', 'Vowel', 'Vowel_Dependent'))
    base_other = UISC == 'Consonant_Placeholder' or U in (0x2015, 0x2022, 0x25FB, 0x25FC, 0x25FD, 0x25FE)
    cgj = UISC == 'Joiner' or bool(UDI) and UGC in ('Mc', 'Me', 'Mn')
    sym_mod = UISC == 'Symbol_Modifier'
    wj = (bool(UDI) and U not in WJ_EXCEPT and UISC == 'Other' and not cgj) or UGC == 'Cn'
    sakot = U == 0x1A60
    rules = [
        ('B', base), ('N', UISC == 'Brahmi_Joining_Number'), ('GB', base_other), ('CGJ', cgj),
        ('F', UISC == 'Consonant_Final' and UGC != 'Lo' or UISC == 'Consonant_Succeeding_Repha'),
        ('FM', UISC == 'Syllable_Modifier'),
        ('M', UISC == 'Consonant_Medial' and UGC != 'Lo' or UISC == 'Consonant_Initial_Postfixed'),
        ('CM', UISC in ('Nukta', 'Gemination_Mark', 'Consonant_Killer')),
        ('SUB', UISC == 'Consonant_Subjoined' and UGC != 'Lo'), ('CS', UISC == 'Consonant_With_Stacker'),
        ('H', UISC == 'Virama' and U != 0x0DCA), ('HVM', U == 0x0DCA), ('HN', UISC == 'Number_Joiner'),
        ('IS', UISC == 'Invisible_Stacker' and not sakot), ('G', UISC == 'Hieroglyph'),
        ('HM', UISC == 'Hieroglyph_Modifier'), ('HR', UISC == 'Hieroglyph_Mirror'),
        ('J', UISC == 'Hieroglyph_Joiner'),
        ('SB', UISC in ('Hieroglyph_Mark_Begin', 'Hieroglyph_Segment_Begin')),
        ('SE', UISC in ('Hieroglyph_Mark_End', 'Hieroglyph_Segment_End')), ('ZWNJ', UISC == 'Non_Joiner'),
        ('O', (UGC == 'Po' or UISC in ('Consonant_Dead', 'Joiner', 'Modifying_Letter', 'Other')) and
         not base and not base_other and not cgj and not sym_mod and not wj),
        ('RK', UISC == 'Reordering_Killer'), ('R', UISC in ('Consonant_Preceding_Repha', 'Consonant_Prefixed')),
        ('Sk', sakot), ('SM', sym_mod),
        ('V', UISC == 'Pure_Killer' or UGC != 'Lo' and UISC in ('Vowel', 'Vowel_Dependent')),
        ('VM', UISC in ('Tone_Mark', 'Cantillation_Mark', 'Register_Shifter', 'Visarga') or
         UGC != 'Lo' and UISC == 'Bindu'),
        ('WJ', wj)]
    found = [k for k, ok in rules if ok]
    assert len(found) == 1, (hex(U), UISC, UIPC, AJT, UDI, UGC, found)
    cat = found[0]
    if U in (0x11302, 0x11303, 0x114C1):
        UIPC = 'Top'
    positions = {
        'F': {'Abv': ['Top'], 'Blw': ['Bottom'], 'Pst': ['Right']},
        'M': {'Abv': ['Top'], 'Blw': ['Bottom', 'Bottom_And_Left', 'Bottom_And_Right'], 'Pst': ['Right'],
              'Pre': ['Left', 'Top_And_Bottom_And_Left']},
        'CM': {'Abv': ['Top'], 'Blw': ['Bottom', 'Overstruck']},
        'V': {'Abv': ['Top', 'Top_And_Bottom', 'Top_And_Bottom_And_Right', 'Top_And_Right'],
              'Blw': ['Bottom', 'Overstruck', 'Bottom_And_Right'], 'Pst': ['Right'],
              'Pre': ['Left', 'Top_And_Left', 'Top_And_Left_And_Right', 'Left_And_Right']},
        'VM': {'Abv': ['Top'], 'Blw': ['Bottom', 'Overstruck'], 'Pst': ['Right'], 'Pre': ['Left']},
        'SM': {'Abv': ['Top'], 'Blw': ['Bottom']},
        'FM': {'Abv': ['Top'], 'Blw': ['Bottom'], 'Pst': ['Not_Applicable']}}.get(cat)
    if positions:
        suffix = [k for k, v in positions.items() if UIPC in v]
        assert len(suffix) == 1, (hex(U), UIPC, cat)
        cat += suffix[0]
    return USE[cat]


use_values = {}
for u in sorted(set(use_isc) | set(use_ipc) | set(ajt) | di):
    if scripts.get(u, 'Unknown') in DISABLED_SCRIPTS:
        continue
    use_values[u] = use_category(u, use_isc.get(u, 'Other'), use_ipc.get(u, 'Not_Applicable'), ajt.get(u, 'jt_X'),
                                 'Default_Ignorable_Code_Point' if u in di else '', gc.get(u, 'Cn'))
use_out = change_points(use_values, 0, lambda u, v: '0x%X' % (u << 8 | v))

# --- Vowel constraints (gen-vowel-constraints.py) -----------------------------------------------------------
vowels = []
for line in open(msuse['IndicShapingInvalidCluster.txt'], encoding='utf-8'):
    line = line.split('#')[0].strip()
    if line:
        seq = [int(x, 16) for x in line.split(';')[0].split()]
        vowels.append(seq + [0] * (3 - len(seq)))
vowels.sort()
vowel_out = ['0x%X' % v for seq in vowels for v in seq]

print('// Owner: shaping-complex. Generated by tests/probes/shaping-complex/gen_complex_data.py; do not edit by hand.')
print('// Unicode 18.0.0 (ArabicShaping, IndicSyllabicCategory, IndicPositionalCategory, Blocks, UnicodeData) and the')
print('// ms-use overrides of HarfBuzz 14.1.0. Tables are change points: each entry starts a run of one value.')
print('#include "fonts/shaping/complex/complex_data.h"\n')
print('namespace web::fonts::complex_data {\n')
for name, values, kind in [('kJoining', joining_out, 'uint32_t'), ('kIndic', indic_out, 'uint32_t'),
                           ('kUse', use_out, 'uint32_t'), ('kShapingTable', shaping, 'uint16_t'),
                           ('kLigatures2', flat2, 'uint16_t'), ('kLigatures3', flat3, 'uint16_t'),
                           ('kMarkLigatures', flatm, 'uint16_t'), ('kVowelConstraints', vowel_out, 'uint32_t')]:
    print('const %s %s[] = {\n%s\n};' % (kind, name, wrap(values)))
    print('const size_t %sCount = %d;\n' % (name, len(values)))
print('const uint32_t kShapingTableFirst = 0x%X, kShapingTableLast = 0x%X;\n' % (first, last))
print('}  // namespace web::fonts::complex_data')
