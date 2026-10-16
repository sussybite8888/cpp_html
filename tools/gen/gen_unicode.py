"""Generates Unicode Character Database tables from third_party/unicode.

Outputs (under <out>/unicode/):
  ucd_tables.h    enums (GeneralCategory, BidiClass, LineBreakClass,
                  EastAsianWidth, Script, GraphemeBreak, WordBreak, SentenceBreak),
                  the UcdRecord struct and flag bits, table sizes, and the
                  declarations of the arrays defined in ucd_tables.inc.
  ucd_tables.inc  two-stage lookup (kStage1[cp >> 7] -> block, kStage2[block*128
                  + (cp & 127)] -> record index), the deduplicated kRecords,
                  decomposition data, canonical composition pairs, simple and
                  special case mappings, case folding, bidi mirroring and
                  bracket pairs.
  idna_table.inc  UTS #46 mapping table as sorted ranges.

Every table is plain `static const` data; the unicode module wraps them in
functions (see unicode/properties.h). Record fields are chosen for the
algorithms the engine implements: UAX #9 (bidi), UAX #14 (line breaking),
UAX #29 (grapheme/word/sentence segmentation), UAX #15 (normalization),
UAX #11 (East Asian width), script itemization for font fallback, and
text-transform.
"""

import os
import re
from collections import OrderedDict

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import format_array, header, parse_args, write_if_changed

MAX_CP = 0x10FFFF
BLOCK_SHIFT = 7
BLOCK_SIZE = 1 << BLOCK_SHIFT

# Flag bits in UcdRecord::flags.
FLAGS = ["WhiteSpace", "DefaultIgnorable", "ExtendedPictographic", "EmojiPresentation", "EmojiModifier",
         "EmojiModifierBase", "Emoji", "BidiMirrored", "FullCompositionExclusion", "JoinControl",
         "VariationSelector", "Alphabetic", "IdeographicProp", "NoncharacterCodePoint", "Dash", "Hyphen"]

GC_NAMES = ["Cn", "Lu", "Ll", "Lt", "Lm", "Lo", "Mn", "Mc", "Me", "Nd", "Nl", "No", "Pc", "Pd", "Ps", "Pe", "Pi",
            "Pf", "Po", "Sm", "Sc", "Sk", "So", "Zs", "Zl", "Zp", "Cc", "Cf", "Cs", "Co"]
BIDI_NAMES = ["L", "R", "AL", "EN", "ES", "ET", "AN", "CS", "NSM", "BN", "B", "S", "WS", "ON", "LRE", "LRO", "RLE",
              "RLO", "PDF", "LRI", "RLI", "FSI", "PDI"]
LB_NAMES = ["XX", "AI", "AK", "AL", "AP", "AS", "B2", "BA", "BB", "BK", "CB", "CJ", "CL", "CM", "CP", "CR", "EB",
            "EM", "EX", "GL", "H2", "H3", "HH", "HL", "HY", "ID", "IN", "IS", "JL", "JT", "JV", "LF", "NL", "NS", "NU",
            "OP", "PO", "PR", "QU", "RI", "SA", "SG", "SP", "SY", "VF", "VI", "WJ", "ZW", "ZWJ"]
EAW_NAMES = ["N", "A", "F", "H", "Na", "W"]
GCB_NAMES = ["Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator", "Prepend", "SpacingMark",
             "L", "V", "T", "LV", "LVT"]
WB_NAMES = ["Other", "CR", "LF", "Newline", "Extend", "ZWJ", "Regional_Indicator", "Format", "Katakana",
            "Hebrew_Letter", "ALetter", "Single_Quote", "Double_Quote", "MidNumLet", "MidLetter", "MidNum",
            "Numeric", "ExtendNumLet", "WSegSpace"]
SB_NAMES = ["Other", "CR", "LF", "Extend", "Sep", "Format", "Sp", "Lower", "Upper", "OLetter", "Numeric",
            "ATerm", "STerm", "Close", "SContinue"]


def parse_ranges(path, field=1):
    """Yields (start, end, value) from a UCD semicolon file."""
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            parts = [p.strip() for p in line.split(";")]
            cps = parts[0]
            if ".." in cps:
                a, b = cps.split("..")
                start, end = int(a, 16), int(b, 16)
            else:
                start = end = int(cps, 16)
            out.append((start, end, parts[field] if len(parts) > field else "", parts))
    return out


def main():
    args = parse_args("Generate Unicode tables")
    ucd = os.path.join(args.source_dir, "third_party", "unicode")

    n = MAX_CP + 1
    gc = bytearray(n)           # index into GC_NAMES (0 = Cn)
    bidi = bytearray(n)         # default L; fixed up below for unassigned ranges
    ccc = bytearray(n)
    lb = bytearray(n)           # XX
    eaw = bytearray(n)          # N
    script = bytearray(n)       # 0 = Unknown
    gcb = bytearray(n)
    wb = bytearray(n)
    sb = bytearray(n)
    flags = [0] * n
    decomp = {}                 # cp -> (is_compat, [cps])
    simple_lower, simple_upper, simple_title = {}, {}, {}
    special = {}                # cp -> (lower, title, upper) lists (unconditional)
    folding = {}
    mirror = {}
    brackets = {}               # cp -> (pair, 'o'|'c')

    # --- UnicodeData.txt ---------------------------------------------------------
    gc_index = {name: i for i, name in enumerate(GC_NAMES)}
    bidi_index = {name: i for i, name in enumerate(BIDI_NAMES)}
    range_start = None
    with open(os.path.join(ucd, "UnicodeData.txt"), encoding="utf-8") as f:
        for line in f:
            fields = line.rstrip("\n").split(";")
            if len(fields) < 15:
                continue
            cp = int(fields[0], 16)
            name = fields[1]
            if name.endswith(", First>"):
                range_start = cp
                continue
            cps = [cp]
            if name.endswith(", Last>") and range_start is not None:
                cps = range(range_start, cp + 1)
                range_start = None
            g = gc_index[fields[2]]
            c = int(fields[3])
            b = bidi_index[fields[4]]
            mirrored = fields[9] == "Y"
            dec = fields[5]
            for x in cps:
                gc[x] = g
                ccc[x] = c
                bidi[x] = b
                if mirrored:
                    flags[x] |= 1 << FLAGS.index("BidiMirrored")
            if dec and len(cps) == 1:
                compat = dec.startswith("<")
                parts = dec.split()
                if compat:
                    parts = parts[1:]
                decomp[cp] = (compat, [int(p, 16) for p in parts])
            if len(cps) == 1:
                if fields[12]:
                    simple_upper[cp] = int(fields[12], 16)
                if fields[13]:
                    simple_lower[cp] = int(fields[13], 16)
                if fields[14]:
                    simple_title[cp] = int(fields[14], 16)

    # Default bidi classes for unassigned code points (DerivedBidiClass rules).
    def set_default_bidi(start, end, cls):
        for x in range(start, end + 1):
            if gc[x] == 0:
                bidi[x] = bidi_index[cls]
    for a, b, cls in [(0x0590, 0x05FF, "R"), (0x07C0, 0x085F, "R"), (0xFB1D, 0xFB4F, "R"),
                      (0x10800, 0x10CFF, "R"), (0x10D40, 0x10EBF, "R"), (0x10F00, 0x10F2F, "R"),
                      (0x10F70, 0x10FFF, "R"), (0x1E800, 0x1EC6F, "R"), (0x1ECC0, 0x1ECFF, "R"),
                      (0x1ED50, 0x1EDFF, "R"), (0x1EF00, 0x1EFFF, "R"), (0x0600, 0x07BF, "AL"),
                      (0x0860, 0x08FF, "AL"), (0xFB50, 0xFDCF, "AL"), (0xFDF0, 0xFDFF, "AL"),
                      (0xFE70, 0xFEFF, "AL"), (0x10D00, 0x10D3F, "AL"), (0x10EC0, 0x10EFF, "AL"),
                      (0x10F30, 0x10F6F, "AL"), (0x1EC70, 0x1ECBF, "AL"), (0x1ED00, 0x1ED4F, "AL"),
                      (0x1EE00, 0x1EEFF, "AL"), (0x20A0, 0x20CF, "ET")]:
        set_default_bidi(a, b, cls)
    for x in range(n):
        if gc[x] == 0 and (0xFDD0 <= x <= 0xFDEF or (x & 0xFFFE) == 0xFFFE):
            bidi[x] = bidi_index["BN"]
            flags[x] |= 1 << FLAGS.index("NoncharacterCodePoint")

    # --- Range property files -------------------------------------------------------
    lb_index = {name: i for i, name in enumerate(LB_NAMES)}
    for start, end, val, _ in parse_ranges(os.path.join(ucd, "LineBreak.txt")):
        v = lb_index.get(val)
        if v is None:
            LB_NAMES.append(val)
            v = lb_index[val] = len(LB_NAMES) - 1
        for x in range(start, end + 1):
            lb[x] = v
    # Unlisted code points default per LineBreak.txt header: ID for CJK ranges, XX otherwise.
    for start, end in [(0x3400, 0x4DBF), (0x4E00, 0x9FFF), (0xF900, 0xFAFF), (0x20000, 0x2FFFD),
                       (0x30000, 0x3FFFD), (0x1F000, 0x1FAFF), (0x1FC00, 0x1FFFD)]:
        for x in range(start, end + 1):
            if lb[x] == 0:
                lb[x] = lb_index["ID"]
    for start, end in [(0x20A0, 0x20CF)]:
        for x in range(start, end + 1):
            if lb[x] == 0:
                lb[x] = lb_index["PR"]

    eaw_index = {name: i for i, name in enumerate(EAW_NAMES)}
    for start, end, val, _ in parse_ranges(os.path.join(ucd, "EastAsianWidth.txt")):
        for x in range(start, end + 1):
            eaw[x] = eaw_index[val]
    for start, end in [(0x3400, 0x4DBF), (0x4E00, 0x9FFF), (0xF900, 0xFAFF), (0x20000, 0x2FFFD),
                       (0x30000, 0x3FFFD)]:
        for x in range(start, end + 1):
            if gc[x] == 0:
                eaw[x] = eaw_index["W"]

    scripts = ["Unknown"]
    script_index = {"Unknown": 0}
    for start, end, val, _ in parse_ranges(os.path.join(ucd, "Scripts.txt")):
        if val not in script_index:
            script_index[val] = len(scripts)
            scripts.append(val)
        for x in range(start, end + 1):
            script[x] = script_index[val]
    assert len(scripts) < 256

    gcb_index = {name: i for i, name in enumerate(GCB_NAMES)}
    for start, end, val, _ in parse_ranges(os.path.join(ucd, "auxiliary", "GraphemeBreakProperty.txt")):
        if val not in gcb_index:
            GCB_NAMES.append(val)
            gcb_index[val] = len(GCB_NAMES) - 1
        for x in range(start, end + 1):
            gcb[x] = gcb_index[val]
    wb_index = {name: i for i, name in enumerate(WB_NAMES)}
    for start, end, val, _ in parse_ranges(os.path.join(ucd, "auxiliary", "WordBreakProperty.txt")):
        if val not in wb_index:
            WB_NAMES.append(val)
            wb_index[val] = len(WB_NAMES) - 1
        for x in range(start, end + 1):
            wb[x] = wb_index[val]
    sb_index = {name: i for i, name in enumerate(SB_NAMES)}
    for start, end, val, _ in parse_ranges(os.path.join(ucd, "auxiliary", "SentenceBreakProperty.txt")):
        if val not in sb_index:
            SB_NAMES.append(val)
            sb_index[val] = len(SB_NAMES) - 1
        for x in range(start, end + 1):
            sb[x] = sb_index[val]

    def set_flag(path, prop_to_flag):
        for start, end, val, _ in parse_ranges(path):
            flag = prop_to_flag.get(val)
            if flag is None:
                continue
            bit = 1 << FLAGS.index(flag)
            for x in range(start, end + 1):
                flags[x] |= bit

    set_flag(os.path.join(ucd, "PropList.txt"), {"White_Space": "WhiteSpace", "Join_Control": "JoinControl",
                                                  "Variation_Selector": "VariationSelector", "Dash": "Dash",
                                                  "Hyphen": "Hyphen", "Ideographic": "IdeographicProp",
                                                  "Noncharacter_Code_Point": "NoncharacterCodePoint"})
    set_flag(os.path.join(ucd, "DerivedCoreProperties.txt"), {"Default_Ignorable_Code_Point": "DefaultIgnorable",
                                                              "Alphabetic": "Alphabetic"})
    set_flag(os.path.join(ucd, "emoji", "emoji-data.txt"), {"Extended_Pictographic": "ExtendedPictographic",
                                                             "Emoji_Presentation": "EmojiPresentation",
                                                             "Emoji_Modifier": "EmojiModifier",
                                                             "Emoji_Modifier_Base": "EmojiModifierBase",
                                                             "Emoji": "Emoji"})
    set_flag(os.path.join(ucd, "DerivedNormalizationProps.txt"), {"Full_Composition_Exclusion": "FullCompositionExclusion"})

    # --- Casing ------------------------------------------------------------------------
    for start, end, _, parts in parse_ranges(os.path.join(ucd, "SpecialCasing.txt")):
        if len(parts) >= 5 and parts[4].strip() == "":
            cp = start
            lower = [int(x, 16) for x in parts[1].split()] if parts[1] else []
            title = [int(x, 16) for x in parts[2].split()] if parts[2] else []
            upper = [int(x, 16) for x in parts[3].split()] if parts[3] else []
            special[cp] = (lower, title, upper)
    for start, end, status, parts in parse_ranges(os.path.join(ucd, "CaseFolding.txt")):
        if status in ("C", "S"):
            folding[start] = int(parts[2], 16)

    # --- Bidi mirroring / brackets ---------------------------------------------------
    for start, end, val, _ in parse_ranges(os.path.join(ucd, "BidiMirroring.txt")):
        mirror[start] = int(val, 16)
    for start, end, val, parts in parse_ranges(os.path.join(ucd, "BidiBrackets.txt")):
        brackets[start] = (int(val, 16), parts[2])

    # --- Build records and two-stage index --------------------------------------
    records = OrderedDict()
    rec_index = [0] * n
    for x in range(n):
        key = (gc[x], bidi[x], lb[x], eaw[x], script[x], gcb[x], wb[x], sb[x], ccc[x], flags[x])
        idx = records.get(key)
        if idx is None:
            idx = records[key] = len(records)
        rec_index[x] = idx
    assert len(records) < 65536
    blocks = OrderedDict()
    stage1 = []
    for b in range(0, n, BLOCK_SIZE):
        key = tuple(rec_index[b:b + BLOCK_SIZE])
        idx = blocks.get(key)
        if idx is None:
            idx = blocks[key] = len(blocks)
        stage1.append(idx)
    stage2 = []
    for key in blocks:
        stage2.extend(key)

    # --- Decomposition / composition --------------------------------------------
    decomp_data = []
    decomp_entries = []
    for cp in sorted(decomp):
        compat, cps = decomp[cp]
        decomp_entries.append((cp, 1 if compat else 0, len(decomp_data), len(cps)))
        decomp_data.extend(cps)
    compositions = []
    excl_bit = 1 << FLAGS.index("FullCompositionExclusion")
    for cp, (compat, cps) in decomp.items():
        if compat or len(cps) != 2 or (flags[cp] & excl_bit):
            continue
        compositions.append((cps[0], cps[1], cp))
    compositions.sort()

    # --- Emit header --------------------------------------------------------------
    def enum(name, names, bits):
        lines = ["enum class %s : uint8_t {" % name]
        for i, v in enumerate(names):
            lines.append("  %s = %d," % (v, i))
        lines.append("  kCount = %d" % len(names))
        lines.append("};")
        assert len(names) <= (1 << bits), (name, len(names))
        return lines

    h = [header("gen_unicode.py", "third_party/unicode (UCD %s)" % open(os.path.join(ucd, "VERSION")).read().strip()),
         "#pragma once", "", "#include <cstddef>", "#include <cstdint>", "", "namespace web::unicode {", ""]
    h += enum("GeneralCategory", GC_NAMES, 5) + [""]
    h += enum("BidiClass", BIDI_NAMES, 5) + [""]
    h += enum("LineBreakClass", LB_NAMES, 6) + [""]
    h += enum("EastAsianWidth", EAW_NAMES, 3) + [""]
    h += enum("Script", scripts, 8) + [""]
    h += enum("GraphemeBreak", GCB_NAMES, 4) + [""]
    h += enum("WordBreak", WB_NAMES, 5) + [""]
    h += enum("SentenceBreak", SB_NAMES, 4) + [""]
    h.append("enum UcdFlag : uint16_t {")
    for i, f in enumerate(FLAGS):
        h.append("  kFlag%s = 1 << %d," % (f, i))
    h.append("};")
    h.append("")
    h.append("struct UcdRecord {")
    h.append("  uint8_t generalCategory;  // GeneralCategory")
    h.append("  uint8_t bidiClass;        // BidiClass")
    h.append("  uint8_t lineBreak;        // LineBreakClass")
    h.append("  uint8_t eastAsianWidth;   // EastAsianWidth")
    h.append("  uint8_t script;           // Script")
    h.append("  uint8_t graphemeBreak;    // GraphemeBreak")
    h.append("  uint8_t wordBreak;        // WordBreak")
    h.append("  uint8_t sentenceBreak;    // SentenceBreak")
    h.append("  uint8_t combiningClass;")
    h.append("  uint16_t flags;           // UcdFlag bits")
    h.append("};")
    h.append("")
    h.append("struct DecompositionEntry { uint32_t cp; uint16_t compat; uint16_t offset; uint16_t length; };")
    h.append("struct CompositionEntry { uint32_t first; uint32_t second; uint32_t composite; };")
    h.append("struct CaseMapping { uint32_t cp; uint32_t mapped; };")
    h.append("struct SpecialCaseEntry { uint32_t cp; uint32_t lower[3]; uint32_t title[3]; uint32_t upper[3]; };")
    h.append("struct BracketEntry { uint32_t cp; uint32_t pair; uint8_t isOpen; };")
    h.append("")
    h.append("constexpr uint32_t kBlockShift = %d;" % BLOCK_SHIFT)
    h.append("constexpr size_t kStage1Size = %d;" % len(stage1))
    h.append("constexpr size_t kStage2Size = %d;" % len(stage2))
    h.append("constexpr size_t kRecordCount = %d;" % len(records))
    h.append("constexpr size_t kDecompositionCount = %d;" % len(decomp_entries))
    h.append("constexpr size_t kDecompositionDataSize = %d;" % len(decomp_data))
    h.append("constexpr size_t kCompositionCount = %d;" % len(compositions))
    h.append("constexpr size_t kSimpleLowerCount = %d;" % len(simple_lower))
    h.append("constexpr size_t kSimpleUpperCount = %d;" % len(simple_upper))
    h.append("constexpr size_t kSimpleTitleCount = %d;" % len(simple_title))
    h.append("constexpr size_t kSpecialCaseCount = %d;" % len(special))
    h.append("constexpr size_t kCaseFoldingCount = %d;" % len(folding))
    h.append("constexpr size_t kBidiMirrorCount = %d;" % len(mirror))
    h.append("constexpr size_t kBidiBracketCount = %d;" % len(brackets))
    h.append("")
    h.append("// Defined in ucd_tables.inc (included once by unicode/properties.cpp).")
    h.append("extern const uint16_t kStage1[kStage1Size];")
    h.append("extern const uint16_t kStage2[kStage2Size];")
    h.append("extern const UcdRecord kRecords[kRecordCount];")
    h.append("extern const DecompositionEntry kDecompositions[kDecompositionCount];")
    h.append("extern const uint32_t kDecompositionData[kDecompositionDataSize];")
    h.append("extern const CompositionEntry kCompositions[kCompositionCount];")
    h.append("extern const CaseMapping kSimpleLower[kSimpleLowerCount];")
    h.append("extern const CaseMapping kSimpleUpper[kSimpleUpperCount];")
    h.append("extern const CaseMapping kSimpleTitle[kSimpleTitleCount];")
    h.append("extern const SpecialCaseEntry kSpecialCasing[kSpecialCaseCount];")
    h.append("extern const CaseMapping kCaseFolding[kCaseFoldingCount];")
    h.append("extern const CaseMapping kBidiMirrors[kBidiMirrorCount];")
    h.append("extern const BracketEntry kBidiBrackets[kBidiBracketCount];")
    h.append("")
    h.append("inline const UcdRecord& ucdRecord(uint32_t cp) {")
    h.append("  if (cp > 0x10FFFF) cp = 0xFFFD;")
    h.append("  return kRecords[kStage2[kStage1[cp >> kBlockShift] * %d + (cp & %d)]];" % (BLOCK_SIZE, BLOCK_SIZE - 1))
    h.append("}")
    h.append("")
    h.append("}  // namespace web::unicode")
    write_if_changed(os.path.join(args.out_dir, "unicode", "ucd_tables.h"), "\n".join(h) + "\n")

    # --- Emit tables -----------------------------------------------------------------
    t = [header("gen_unicode.py", "third_party/unicode"),
         "// Included once by unicode/properties.cpp inside namespace web::unicode."]
    t.append("const uint16_t kStage1[kStage1Size] = {")
    t.append(format_array(stage1, 24))
    t.append("};")
    t.append("const uint16_t kStage2[kStage2Size] = {")
    t.append(format_array(stage2, 24))
    t.append("};")
    t.append("const UcdRecord kRecords[kRecordCount] = {")
    for key in records:
        t.append("  {%d, %d, %d, %d, %d, %d, %d, %d, %d, 0x%04X}," % key)
    t.append("};")
    t.append("const DecompositionEntry kDecompositions[kDecompositionCount] = {")
    for e in decomp_entries:
        t.append("  {0x%04X, %d, %d, %d}," % e)
    t.append("};")
    t.append("const uint32_t kDecompositionData[kDecompositionDataSize] = {")
    t.append(format_array(decomp_data, 12, "0x%04X"))
    t.append("};")
    t.append("const CompositionEntry kCompositions[kCompositionCount] = {")
    for a, b, c in compositions:
        t.append("  {0x%04X, 0x%04X, 0x%04X}," % (a, b, c))
    t.append("};")
    for name, table in (("kSimpleLower", simple_lower), ("kSimpleUpper", simple_upper), ("kSimpleTitle", simple_title),
                        ("kCaseFolding", folding), ("kBidiMirrors", mirror)):
        t.append("const CaseMapping %s[%d] = {" % (name, len(table)))
        for cp in sorted(table):
            t.append("  {0x%04X, 0x%04X}," % (cp, table[cp]))
        t.append("};")
    t.append("const SpecialCaseEntry kSpecialCasing[kSpecialCaseCount] = {")

    def trip(v):
        v = (v + [0, 0, 0])[:3]
        return "{0x%04X, 0x%04X, 0x%04X}" % tuple(v)
    for cp in sorted(special):
        lo, ti, up = special[cp]
        t.append("  {0x%04X, %s, %s, %s}," % (cp, trip(lo), trip(ti), trip(up)))
    t.append("};")
    t.append("const BracketEntry kBidiBrackets[kBidiBracketCount] = {")
    for cp in sorted(brackets):
        pair, kind = brackets[cp]
        t.append("  {0x%04X, 0x%04X, %d}," % (cp, pair, 1 if kind == "o" else 0))
    t.append("};")
    write_if_changed(os.path.join(args.out_dir, "unicode", "ucd_tables.inc"), "\n".join(t) + "\n")

    # --- IDNA mapping table -----------------------------------------------------------
    statuses = ["valid", "ignored", "mapped", "deviation", "disallowed", "disallowed_STD3_valid",
                "disallowed_STD3_mapped"]
    idna_data = []
    idna_rows = []
    for start, end, status, parts in parse_ranges(os.path.join(ucd, "IdnaMappingTable.txt")):
        mapping = parts[2].split() if len(parts) > 2 and parts[2] else []
        off = len(idna_data)
        idna_data.extend(int(m, 16) for m in mapping)
        idna_rows.append((start, end, statuses.index(status), off, len(mapping)))
    t = [header("gen_unicode.py", "third_party/unicode/IdnaMappingTable.txt"),
         "// Included once by unicode/idna.cpp inside namespace web::unicode.",
         "enum class IdnaStatus : uint8_t { " + ", ".join(
             "Valid, Ignored, Mapped, Deviation, Disallowed, DisallowedStd3Valid, DisallowedStd3Mapped".split(", ")) + " };",
         "struct IdnaRange { uint32_t start; uint32_t end; uint8_t status; uint32_t mappingOffset; uint8_t mappingLength; };",
         "static const IdnaRange kIdnaRanges[%d] = {" % len(idna_rows)]
    for row in idna_rows:
        t.append("  {0x%04X, 0x%04X, %d, %d, %d}," % row)
    t.append("};")
    t.append("static constexpr size_t kIdnaRangeCount = %d;" % len(idna_rows))
    t.append("static const uint32_t kIdnaMappingData[%d] = {" % max(len(idna_data), 1))
    t.append(format_array(idna_data or [0], 12, "0x%04X"))
    t.append("};")
    write_if_changed(os.path.join(args.out_dir, "unicode", "idna_table.inc"), "\n".join(t) + "\n")


if __name__ == "__main__":
    main()
