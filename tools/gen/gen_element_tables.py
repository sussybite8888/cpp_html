"""Generates well-known element and attribute name tables.

Inputs: webref elements/html.json, SVG2.json, mathml-core.json (tag name ->
IDL interface), tools/gen/attribute_names.txt (curated attribute names) and
every src/*/*/attribute_names_*.txt (one per package, globbed: a package that
needs more well-known attribute names adds its own file, e.g.
src/html/elements/attribute_names_forms.txt). All files hold one name per line,
`#` starts a comment; the union is sorted and deduplicated.

Outputs (under <out>/dom/):
  element_names.h     namespaces web::html_names / svg_names / mathml_names with
                      `extern const AtomicString kDiv;` etc., tag -> interface
                      lookup declarations, and initWellKnownNames().
  element_names.inc   X-macro lists: HTML_TAG(ident, "name", "Interface") ...
  attribute_names.h   namespace web::attr_names with extern AtomicStrings.
  attribute_names.inc X-macro list ATTR(ident, "name").

The X-macro .inc files let the dom module define the storage and let the
html/svg modules build their element factories from the same list.
"""

import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import (c_string, header, parse_args, read_json, to_constant,
                    write_if_changed)


def load_elements(path):
    data = read_json(path)
    out = []
    seen = set()
    for e in data["elements"]:
        name = e["name"]
        if name in seen:
            continue
        seen.add(name)
        out.append((name, e.get("interface", "")))
    return out


def main():
    args = parse_args("Generate element and attribute name tables")
    el_dir = os.path.join(args.source_dir, "third_party", "webref", "elements")
    html = load_elements(os.path.join(el_dir, "html.json"))
    svg = load_elements(os.path.join(el_dir, "SVG2.json"))
    mathml = load_elements(os.path.join(el_dir, "mathml-core.json"))

    # Obsolete/legacy HTML elements the parser must still know (the webref
    # list covers only conforming elements).
    legacy = [
        ("acronym", "HTMLElement"), ("applet", "HTMLUnknownElement"), ("basefont", "HTMLElement"),
        ("bgsound", "HTMLUnknownElement"), ("big", "HTMLElement"), ("blink", "HTMLUnknownElement"),
        ("center", "HTMLElement"), ("dir", "HTMLDirectoryElement"), ("font", "HTMLFontElement"),
        ("frame", "HTMLFrameElement"), ("frameset", "HTMLFrameSetElement"), ("isindex", "HTMLUnknownElement"),
        ("keygen", "HTMLUnknownElement"), ("listing", "HTMLPreElement"), ("marquee", "HTMLMarqueeElement"),
        ("menuitem", "HTMLElement"), ("multicol", "HTMLUnknownElement"), ("nextid", "HTMLUnknownElement"),
        ("nobr", "HTMLElement"), ("noembed", "HTMLElement"), ("noframes", "HTMLElement"),
        ("param", "HTMLParamElement"), ("plaintext", "HTMLElement"), ("rb", "HTMLElement"),
        ("rtc", "HTMLElement"), ("spacer", "HTMLUnknownElement"), ("strike", "HTMLElement"),
        ("tt", "HTMLElement"), ("xmp", "HTMLPreElement"), ("image", "HTMLUnknownElement"),
        ("portal", "HTMLUnknownElement"),
    ]
    names = {n for n, _ in html}
    for n, i in legacy:
        if n not in names:
            html.append((n, i))
            names.add(n)
    html.sort()
    svg.sort()
    mathml.sort()

    attr_files = [os.path.join(args.source_dir, "tools", "gen", "attribute_names.txt")]
    attr_files += sorted(glob.glob(os.path.join(args.source_dir, "src", "*", "*", "attribute_names_*.txt")))
    attrs = []
    seen_attrs = set()
    for path in attr_files:
        with open(path, encoding="utf-8") as f:
            for line in f:
                line = line.split("#", 1)[0].strip()
                if line and line not in seen_attrs:
                    seen_attrs.add(line)
                    attrs.append(line)
    attrs.sort()

    src = "third_party/webref/elements/*.json, tools/gen/attribute_names.txt, src/*/*/attribute_names_*.txt"

    # element_names.inc
    out = [header("gen_element_tables.py", src),
           "// X-macro lists. Define HTML_TAG(ident, name, interface) etc. before including.",
           "#ifdef HTML_TAG"]
    for name, iface in html:
        out.append("HTML_TAG(%s, %s, %s)" % (to_constant(name), c_string(name), c_string(iface or "HTMLElement")))
    out += ["#endif", "#ifdef SVG_TAG"]
    for name, iface in svg:
        out.append("SVG_TAG(%s, %s, %s)" % (to_constant(name), c_string(name), c_string(iface or "SVGElement")))
    out += ["#endif", "#ifdef MATHML_TAG"]
    for name, iface in mathml:
        out.append("MATHML_TAG(%s, %s, %s)" % (to_constant(name), c_string(name), c_string(iface or "MathMLElement")))
    out += ["#endif"]
    write_if_changed(os.path.join(args.out_dir, "dom", "element_names.inc"), "\n".join(out) + "\n")

    # element_names.h
    out = [header("gen_element_tables.py", src), "#pragma once", "", '#include "base/atomic_string.h"', "",
           "namespace web {", "",
           "// Namespace URIs.",
           "namespace ns_names {",
           "extern const AtomicString kHTML;    // http://www.w3.org/1999/xhtml",
           "extern const AtomicString kSVG;     // http://www.w3.org/2000/svg",
           "extern const AtomicString kMathML;  // http://www.w3.org/1998/Math/MathML",
           "extern const AtomicString kXLink;   // http://www.w3.org/1999/xlink",
           "extern const AtomicString kXML;     // http://www.w3.org/XML/1998/namespace",
           "extern const AtomicString kXMLNS;   // http://www.w3.org/2000/xmlns/",
           "}  // namespace ns_names", "",
           "namespace html_names {"]
    for name, _ in html:
        out.append("extern const AtomicString %s;  // <%s>" % (to_constant(name), name))
    out += ["constexpr size_t kCount = %d;" % len(html),
            "// Interface name for a known HTML tag (\"HTMLDivElement\"), or nullptr.",
            "const char* interfaceForTag(const AtomicString& localName);",
            "}  // namespace html_names", "", "namespace svg_names {"]
    for name, _ in svg:
        out.append("extern const AtomicString %s;  // <%s>" % (to_constant(name), name))
    out += ["constexpr size_t kCount = %d;" % len(svg),
            "const char* interfaceForTag(const AtomicString& localName);",
            "}  // namespace svg_names", "", "namespace mathml_names {"]
    for name, _ in mathml:
        out.append("extern const AtomicString %s;  // <%s>" % (to_constant(name), name))
    out += ["constexpr size_t kCount = %d;" % len(mathml),
            "const char* interfaceForTag(const AtomicString& localName);",
            "}  // namespace mathml_names", "",
            "// Interns every well-known name. Called once by dom before any Document is",
            "// created (idempotent). Also initialises attr_names.",
            "void initWellKnownNames();", "",
            "}  // namespace web"]
    write_if_changed(os.path.join(args.out_dir, "dom", "element_names.h"), "\n".join(out) + "\n")

    # attribute_names.inc / .h
    out = [header("gen_element_tables.py", src), "#ifdef ATTR"]
    for a in attrs:
        out.append("ATTR(%s, %s)" % (to_constant(a), c_string(a)))
    out.append("#endif")
    write_if_changed(os.path.join(args.out_dir, "dom", "attribute_names.inc"), "\n".join(out) + "\n")

    out = [header("gen_element_tables.py", src), "#pragma once", "", '#include "base/atomic_string.h"', "",
           "namespace web::attr_names {"]
    for a in attrs:
        out.append("extern const AtomicString %s;  // %s" % (to_constant(a), a))
    out += ["constexpr size_t kCount = %d;" % len(attrs), "}  // namespace web::attr_names"]
    write_if_changed(os.path.join(args.out_dir, "dom", "attribute_names.h"), "\n".join(out) + "\n")


if __name__ == "__main__":
    main()
