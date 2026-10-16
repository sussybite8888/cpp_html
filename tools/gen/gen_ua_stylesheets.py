"""Embeds Blink's UA stylesheets (third_party/chromium-ua/*.css) as string
literals: <out>/style/ua_stylesheets.inc defines

    static const char kUAStyleSheet_html[] = R"__UA__(...)__UA__";
    ...
    static const struct { const char* name; const char* text; size_t length; } kUAStyleSheets[] = {...};
"""

import glob
import os

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import header, parse_args, read_text, write_if_changed


def main():
    args = parse_args("Embed UA stylesheets")
    css_dir = os.path.join(args.source_dir, "third_party", "chromium-ua")
    files = sorted(glob.glob(os.path.join(css_dir, "*.css")))
    out = [header("gen_ua_stylesheets.py", "third_party/chromium-ua/*.css"),
           "// Included by style/ua_stylesheets.cpp inside namespace web::style."]
    names = []
    for path in files:
        name = os.path.basename(path)[:-4].replace("-", "_")
        text = read_text(path)
        assert ")__UA__\"" not in text
        # Split very long literals into chunks to stay well under compiler limits.
        out.append("static const char kUAStyleSheet_%s[] =" % name)
        chunk_size = 60000
        for i in range(0, max(len(text), 1), chunk_size):
            out.append('  R"__UA__(%s)__UA__"' % text[i:i + chunk_size])
        out[-1] += ";"
        names.append(name)
    out.append("static const struct { const char* name; const char* text; } kUAStyleSheets[] = {")
    for name in names:
        out.append('  {"%s", kUAStyleSheet_%s},' % (name, name))
    out.append("};")
    out.append("static constexpr size_t kUAStyleSheetCount = %d;" % len(names))
    write_if_changed(os.path.join(args.out_dir, "style", "ua_stylesheets.inc"), "\n".join(out) + "\n")


if __name__ == "__main__":
    main()
