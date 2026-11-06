#!/usr/bin/env python3
"""Compact expectations for src/layout/test/inline_lines_test.cpp from Chrome's layout JSON:

  node tools/chrome/chrome_ref.mjs <page>.html --layout /tmp/ref.json --no-style
  extract_expected.py /tmp/ref.json > <page>.expected.json

{"<path under body>": {"box": [x, y, w, h], "rects": [...], "text": {"<child>": [[x, y, w, h, start, end], ...]},
                       "pseudo": {"<type>": [x, y, w, h]}}}. The rects only when they differ from the box.
"""
import json
import sys

BODY = "/html[1]/body[1]"


def main():
    out = {"#document": [json.load(open(sys.argv[1]))["document"][k] for k in ("scrollWidth", "scrollHeight")]}
    for node in json.load(open(sys.argv[1]))["nodes"]:
        if not node["path"].startswith(BODY):
            continue
        entry = {"box": node.get("box")}
        if node.get("rects"):
            entry["rects"] = node["rects"]
        if node.get("text"):
            entry["text"] = {str(t["child"]): t["fragments"] for t in node["text"]}
        if node.get("pseudo"):
            entry["pseudo"] = {p["type"]: p["box"] for p in node["pseudo"]}
        out[node["path"][len(BODY):] or "/"] = entry
    print(json.dumps(out, separators=(",", ":")))


if __name__ == "__main__":
    main()
