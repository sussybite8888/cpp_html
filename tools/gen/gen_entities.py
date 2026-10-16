"""Generates the HTML named character reference table from entities.json.

Output <out>/html/entity_table.inc: a sorted array of
    {"AElig;", 198, 0}, ...
(name without the leading '&', first code point, second code point or 0),
sorted by name bytewise so the tokenizer can binary-search / walk prefixes
while implementing the "longest match" rule for legacy entities without ';'.
"""

import os

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import c_string, header, parse_args, read_json, write_if_changed


def main():
    args = parse_args("Generate the named character reference table")
    path = os.path.join(args.source_dir, "third_party", "whatwg", "entities.json")
    data = read_json(path)
    rows = []
    for name, info in data.items():
        assert name.startswith("&")
        cps = info["codepoints"]
        assert 1 <= len(cps) <= 2
        rows.append((name[1:], cps[0], cps[1] if len(cps) > 1 else 0))
    rows.sort(key=lambda r: r[0].encode("utf-8"))
    out = [header("gen_entities.py", "third_party/whatwg/entities.json"),
           "// Included by html/parser/entities.cpp inside namespace web::html.",
           "struct EntityEntry { const char* name; uint32_t first; uint32_t second; };",
           "static const EntityEntry kEntities[] = {"]
    for name, a, b in rows:
        out.append("  {%s, 0x%04X, 0x%04X}," % (c_string(name), a, b))
    out.append("};")
    out.append("static constexpr size_t kEntityCount = %d;" % len(rows))
    longest = max(len(r[0]) for r in rows)
    out.append("static constexpr size_t kLongestEntityName = %d;" % longest)
    write_if_changed(os.path.join(args.out_dir, "html", "entity_table.inc"), "\n".join(out) + "\n")


if __name__ == "__main__":
    main()
