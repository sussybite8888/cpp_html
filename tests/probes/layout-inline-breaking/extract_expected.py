#!/usr/bin/env python3
"""Compact expectations for src/layout/test/inline_items_test.cpp from Chrome's layout JSON (tools/chrome/chrome_ref.mjs
<page> --layout <out> --no-style).

  extract_expected.py offsets <ref.json>   {"<path under body>#<child>":"start-end start-end ..."}: the text offsets per Text node
  extract_expected.py widths <ref.json>    {"<id>":width}: the border box width of every top-level element with an id
"""
import json
import sys

BODY = "/html[1]/body[1]"


def main():
    mode, path = sys.argv[1], sys.argv[2]
    nodes = json.load(open(path))["nodes"]
    out = {}
    for node in nodes:
        if not node["path"].startswith(BODY + "/"):
            continue
        rel = node["path"][len(BODY):]
        if mode == "widths":
            if node.get("id") and rel.count("/") == 1 and node.get("box"):
                out[node["id"]] = node["box"][2]
            continue
        for t in node.get("text", []):
            out["%s#%d" % (rel, t["child"])] = " ".join("%d-%d" % (f[4], f[5]) for f in t["fragments"])
    print(json.dumps(out, separators=(",", ":")))


if __name__ == "__main__":
    main()
