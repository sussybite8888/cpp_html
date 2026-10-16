"""Generates WHATWG Encoding Standard tables.

Outputs (under <out>/encoding/):
  encoding_labels.inc      ENCODING(ident, "Name") for every encoding, then
                           LABEL("label", ident) for every label (lowercase).
  single_byte_indexes.inc  const uint16_t kIndex_<ident>[128] for each
                           single-byte encoding (0xFFFD marks unmapped).
  multi_byte_indexes.inc   pointer tables for big5, euc-kr, gb18030, jis0208,
                           jis0212 (0xFFFF = unmapped) and the gb18030 ranges.
"""

import os

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import (c_string, format_array, header, parse_args, read_json,
                    to_pascal, write_if_changed)

SINGLE_BYTE = ["ibm866", "iso-8859-2", "iso-8859-3", "iso-8859-4", "iso-8859-5", "iso-8859-6", "iso-8859-7",
               "iso-8859-8", "iso-8859-10", "iso-8859-13", "iso-8859-14", "iso-8859-15", "iso-8859-16",
               "koi8-r", "koi8-u", "macintosh", "windows-874", "windows-1250", "windows-1251", "windows-1252",
               "windows-1253", "windows-1254", "windows-1255", "windows-1256", "windows-1257", "windows-1258",
               "x-mac-cyrillic"]
MULTI_BYTE = ["big5", "euc-kr", "gb18030", "jis0208", "jis0212"]


def ident(name):
    return to_pascal(name.lower())


def main():
    args = parse_args("Generate encoding tables")
    whatwg = os.path.join(args.source_dir, "third_party", "whatwg")
    encodings = read_json(os.path.join(whatwg, "encodings.json"))
    indexes = read_json(os.path.join(whatwg, "indexes.json"))

    out = [header("gen_encodings.py", "third_party/whatwg/encodings.json"), "#ifdef ENCODING"]
    all_encodings = []
    for group in encodings:
        for enc in group["encodings"]:
            all_encodings.append(enc)
            out.append("ENCODING(%s, %s)" % (ident(enc["name"]), c_string(enc["name"])))
    out += ["#endif", "#ifdef LABEL"]
    for enc in all_encodings:
        for label in enc["labels"]:
            out.append("LABEL(%s, %s)" % (c_string(label.lower()), ident(enc["name"])))
    out.append("#endif")
    write_if_changed(os.path.join(args.out_dir, "encoding", "encoding_labels.inc"), "\n".join(out) + "\n")

    out = [header("gen_encodings.py", "third_party/whatwg/indexes.json"),
           "// Byte 0x80+i maps to kIndex_<enc>[i]; 0xFFFD means unmapped (error)."]
    for name in SINGLE_BYTE:
        table = indexes[name]
        assert len(table) == 128, name
        vals = [0xFFFD if v is None else v for v in table]
        out.append("static const uint16_t kIndex_%s[128] = {" % ident(name))
        out.append(format_array(vals, 16, "0x%04X"))
        out.append("};")
    out.append("#ifdef SINGLE_BYTE_INDEX")
    for name in SINGLE_BYTE:
        out.append("SINGLE_BYTE_INDEX(%s, kIndex_%s)" % (ident(name), ident(name)))
    out.append("#endif")
    write_if_changed(os.path.join(args.out_dir, "encoding", "single_byte_indexes.inc"), "\n".join(out) + "\n")

    out = [header("gen_encodings.py", "third_party/whatwg/indexes.json"),
           "// Pointer -> code point tables; 0xFFFF means unmapped. Indexed by the",
           "// 'index pointer' as defined by the Encoding Standard for each encoding."]
    for name in MULTI_BYTE:
        table = indexes[name]
        vals = [0xFFFF if v is None else v for v in table]
        out.append("static const uint32_t kIndex_%s[%d] = {" % (ident(name), len(vals)))
        out.append(format_array(vals, 12, "0x%05X"))
        out.append("};")
        out.append("static constexpr size_t kIndex_%s_Size = %d;" % (ident(name), len(vals)))
    ranges = indexes["gb18030-ranges"]
    out.append("// index gb18030 ranges: pairs of (pointer, code point).")
    out.append("static const uint32_t kIndexGb18030Ranges[%d][2] = {" % len(ranges))
    for p, cp in ranges:
        out.append("  {%d, 0x%05X}," % (p, cp))
    out.append("};")
    out.append("static constexpr size_t kIndexGb18030RangesSize = %d;" % len(ranges))
    write_if_changed(os.path.join(args.out_dir, "encoding", "multi_byte_indexes.inc"), "\n".join(out) + "\n")


if __name__ == "__main__":
    main()
