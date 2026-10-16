"""Shared helpers for cpp_html build-time generators.

Every generator is invoked as
    python3 -I tools/gen/<name>.py --source-dir <repo> --out-dir <build>/generated [extra]
and must use only the Python standard library. Output files are rewritten
only when their content changes so that incremental builds stay fast.
"""

import argparse
import json
import os
import re
import sys


def parse_args(description, extra=None):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--source-dir", required=True)
    parser.add_argument("--out-dir", required=True)
    if extra:
        extra(parser)
    return parser.parse_args()


def read_json(path):
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def read_text(path):
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


def write_if_changed(path, content):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.exists(path):
        with open(path, "r", encoding="utf-8") as f:
            if f.read() == content:
                return False
    with open(path, "w", encoding="utf-8") as f:
        f.write(content)
    return True


HEADER = "// GENERATED FILE - DO NOT EDIT. Produced by tools/gen/{script} from {source}.\n"


def header(script, source):
    return HEADER.format(script=script, source=source)


_ident_re = re.compile(r"[^A-Za-z0-9_]")


def to_pascal(name):
    """'background-color' -> 'BackgroundColor'; '-webkit-foo' -> 'WebkitFoo'; '--x' -> 'Variable'."""
    parts = [p for p in re.split(r"[-_\s]+", name) if p]
    out = "".join(p[:1].upper() + p[1:] for p in parts)
    out = _ident_re.sub("", out)
    if out and out[0].isdigit():
        out = "N" + out
    return out or "Empty"


def to_camel(name):
    p = to_pascal(name)
    return p[:1].lower() + p[1:]


def to_constant(name):
    """'div' -> 'kDiv'; 'accept-charset' -> 'kAcceptCharset'."""
    return "k" + to_pascal(name)


def c_string(s):
    """Returns a C string literal for the given Python str (UTF-8 encoded)."""
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch == '"':
            out.append('\\"')
        elif ch == "\\":
            out.append("\\\\")
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif 0x20 <= o < 0x7F:
            out.append(ch)
        else:
            for b in ch.encode("utf-8", "surrogatepass"):
                out.append("\\%03o" % b)
    out.append('"')
    return "".join(out)


def u16_literal(s):
    """UTF-16 code units of s as a C initializer list (without braces)."""
    units = []
    for ch in s:
        o = ord(ch)
        if o >= 0x10000:
            o -= 0x10000
            units.append(0xD800 + (o >> 10))
            units.append(0xDC00 + (o & 0x3FF))
        else:
            units.append(o)
    return ", ".join("0x%04X" % u for u in units)


def chunk(seq, n):
    for i in range(0, len(seq), n):
        yield seq[i:i + n]


def format_array(values, per_line=16, fmt="%d"):
    lines = []
    for row in chunk(list(values), per_line):
        lines.append("  " + ", ".join(fmt % v for v in row) + ",")
    return "\n".join(lines)


def die(msg):
    sys.stderr.write("error: %s\n" % msg)
    sys.exit(1)
