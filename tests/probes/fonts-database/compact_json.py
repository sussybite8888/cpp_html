#!/usr/bin/env python3
"""Rewrites JSON files on a single line (same content, no whitespace): compact_json.py file.json...

The Chrome captures of this directory are large and are only read by tests; one physical line each keeps the repository's
line budget (tools/loc.py counts physical lines) for code.
"""
import json, sys

for path in sys.argv[1:]:
    with open(path, encoding='utf-8') as f:
        data = json.load(f)
    with open(path, 'w', encoding='utf-8') as f:
        f.write(json.dumps(data, ensure_ascii=False, separators=(',', ':')) + '\n')
