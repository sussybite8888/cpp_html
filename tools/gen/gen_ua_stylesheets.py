"""Embeds Blink's UA stylesheets as string literals and the Blink feature table.

Inputs:
  third_party/chromium-ua/*.css          Blink sheets (name = file stem: html, quirks, ...)
  src/*/ua/*.css, src/*/*/ua/*.css       in-tree sheets (name = <module>_<file stem>, where
                                         <module> is the first directory under src/:
                                         src/style/ua/mac.css -> style_mac,
                                         src/html/mathml/ua/mathml.css -> html_mathml)
  third_party/chromium-ua/blink_features.json  (optional) the blink-feature() names the
                                         sheets use with their status at the Chrome branch

Outputs:
  <out>/style/ua_stylesheets.inc   defines

      static const char kUAStyleSheet_html[] = R"__UA__(...)__UA__";
      ...
      static const struct { const char* name; const char* text; } kUAStyleSheets[] = {...};
      static constexpr size_t kUAStyleSheetCount = N;

  <out>/css/blink_features.inc     defines

      static const struct { const char* name; bool enabled; } kBlinkFeatures[] = {...};  // sorted by name
      static constexpr size_t kBlinkFeatureCount = N;

    With no blink_features.json the table has no entries (one placeholder row
    {"", false} keeps the array non-empty; kBlinkFeatureCount is 0), so every
    blink-feature() evaluates to false.

blink_features.json accepts: {"name": "stable", ...}; {"name": true, ...};
{"name": {"status": "stable"} or {"enabled": true}, ...}; {"features": <any of
those>}; or a list of {"name": ..., "status"/"enabled": ...}. A feature is
enabled iff its status is "stable" (or enabled is true).
"""

import glob
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import c_string, header, parse_args, read_json, read_text, write_if_changed

CHUNK = 60000


def stylesheet_inputs(source_dir):
    """Returns [(table name, path)] with the Blink sheets first, then in-tree sheets, each sorted."""
    sheets = []
    for path in sorted(glob.glob(os.path.join(source_dir, "third_party", "chromium-ua", "*.css"))):
        sheets.append((os.path.basename(path)[:-4].replace("-", "_"), path))
    local = []
    src = os.path.join(source_dir, "src")
    for pattern in ("*/ua/*.css", "*/*/ua/*.css"):
        for path in glob.glob(os.path.join(src, pattern)):
            module = os.path.relpath(path, src).split(os.sep)[0]
            stem = os.path.basename(path)[:-4].replace("-", "_")
            local.append(("%s_%s" % (module, stem), path))
    local.sort()
    names = [n for n, _ in sheets]
    for n, p in local:
        if n in names:
            raise SystemExit("error: duplicate UA stylesheet name %s (%s)" % (n, p))
        names.append(n)
    return sheets + local


def feature_enabled(value):
    if isinstance(value, bool):
        return value
    if isinstance(value, str):
        return value.strip().lower() == "stable"
    if isinstance(value, dict):
        if "enabled" in value:
            return bool(value["enabled"])
        return feature_enabled(value.get("status", ""))
    return False


def load_blink_features(path):
    if not os.path.exists(path):
        return {}
    data = read_json(path)
    if isinstance(data, dict) and isinstance(data.get("features"), (dict, list)):
        data = data["features"]
    result = {}
    if isinstance(data, list):
        for item in data:
            if isinstance(item, dict) and item.get("name"):
                result[item["name"]] = feature_enabled(item)
    elif isinstance(data, dict):
        for name, value in data.items():
            if name.startswith("_"):  # _comment and the like
                continue
            result[name] = feature_enabled(value)
    return result


def main():
    args = parse_args("Embed UA stylesheets")
    sheets = stylesheet_inputs(args.source_dir)
    out = [header("gen_ua_stylesheets.py", "third_party/chromium-ua/*.css, src/*/ua/*.css"),
           "// Included by style/ua_stylesheets.cpp inside namespace web::style."]
    names = []
    for name, path in sheets:
        text = read_text(path)
        if ")__UA__\"" in text:
            raise SystemExit("error: %s contains the raw-string terminator" % path)
        # Split very long literals into chunks to stay well under compiler limits.
        out.append("static const char kUAStyleSheet_%s[] =" % name)
        for i in range(0, max(len(text), 1), CHUNK):
            out.append('  R"__UA__(%s)__UA__"' % text[i:i + CHUNK])
        out[-1] += ";"
        names.append(name)
    out.append("static const struct { const char* name; const char* text; } kUAStyleSheets[] = {")
    for name in names:
        out.append('  {"%s", kUAStyleSheet_%s},' % (name, name))
    out.append("};")
    out.append("static constexpr size_t kUAStyleSheetCount = %d;" % len(names))
    write_if_changed(os.path.join(args.out_dir, "style", "ua_stylesheets.inc"), "\n".join(out) + "\n")

    features = load_blink_features(os.path.join(args.source_dir, "third_party", "chromium-ua", "blink_features.json"))
    out = [header("gen_ua_stylesheets.py", "third_party/chromium-ua/blink_features.json"),
           "// Included by css/conditional/supports.cpp inside namespace web::css.",
           "// blink-feature(X) names with their status at the Chrome release branch (stable = enabled),",
           "// sorted by name. Empty when blink_features.json is absent: every feature is then off.",
           "static const struct { const char* name; bool enabled; } kBlinkFeatures[] = {"]
    for name in sorted(features):
        out.append("  {%s, %s}," % (c_string(name), "true" if features[name] else "false"))
    if not features:
        out.append('  {"", false},  // placeholder: kBlinkFeatureCount is 0')
    out.append("};")
    out.append("static constexpr size_t kBlinkFeatureCount = %d;" % len(features))
    write_if_changed(os.path.join(args.out_dir, "css", "blink_features.inc"), "\n".join(out) + "\n")


if __name__ == "__main__":
    main()
