"""Generates the CSS property registry from webref css/*.json.

Outputs (under <out>/css/):
  property_ids.h      enum class PropertyId (one per longhand/shorthand, plus
                      Invalid and Variable for custom properties), kPropertyCount,
                      and the PropertyMeta struct used by property_table.inc.
  property_table.inc  one PropertyMeta initializer per property, in enum order.
  keyword_ids.h       enum class Keyword: every identifier that appears in any
                      property value grammar (plus overrides), for fast keyword
                      parsing and ComputedStyle storage.
  keyword_table.inc   keyword names in enum order.

Duplicate property names across specs are merged: the entry with a `value`
grammar is the base definition and `newValues` from other specs are appended
with " | ". tools/gen/css_property_overrides.json adds vendor-prefixed and
Blink-only properties, aliases, and corrections (e.g. marking shorthands and
their longhands when the grammar does not reference <'longhand'> directly).
"""

import glob
import os
import re

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import (c_string, header, parse_args, read_json, to_pascal,
                    write_if_changed)

LONGHAND_REF = re.compile(r"<'([a-z0-9-]+)'>")
IDENT = re.compile(r"(?<![<'\w-])(-?[a-z][a-z0-9-]*)(?![\w-]*['>(])")


def main():
    args = parse_args("Generate the CSS property registry")
    css_dir = os.path.join(args.source_dir, "third_party", "webref", "css")
    overrides = read_json(os.path.join(args.source_dir, "tools", "gen", "css_property_overrides.json"))

    props = {}
    order = []
    for path in sorted(glob.glob(os.path.join(css_dir, "*.json"))):
        data = read_json(path)
        spec = os.path.basename(path)[:-5]
        for p in data.get("properties", []):
            name = p["name"]
            if name not in props:
                props[name] = {"name": name, "spec": spec, "value": "", "newValues": [], "initial": "",
                               "inherited": "", "appliesTo": "", "percentages": "", "computedValue": "",
                               "animationType": "", "styleDeclaration": [], "logicalPropertyGroup": ""}
                order.append(name)
            entry = props[name]
            if p.get("value") and not entry["value"]:
                entry["value"] = p["value"]
                entry["spec"] = spec
                for k in ("initial", "inherited", "appliesTo", "percentages", "computedValue", "animationType",
                          "logicalPropertyGroup"):
                    if p.get(k):
                        entry[k] = p[k]
            if p.get("newValues"):
                entry["newValues"].append(p["newValues"])
            for k in ("initial", "inherited", "appliesTo", "percentages", "computedValue", "animationType",
                      "logicalPropertyGroup"):
                if not entry[k] and p.get(k):
                    entry[k] = p[k]
            if p.get("styleDeclaration"):
                for s in p["styleDeclaration"]:
                    if s not in entry["styleDeclaration"]:
                        entry["styleDeclaration"].append(s)

    # Drop properties that are not real properties (webref sometimes lists
    # descriptors or placeholders) and apply overrides.
    removed = set(overrides.get("remove", []))
    order = [n for n in order if n not in removed]
    for extra in overrides.get("add", []):
        name = extra["name"]
        if name not in props:
            order.append(name)
            props[name] = {"name": name, "spec": "override", "value": "", "newValues": [], "initial": "",
                           "inherited": "", "appliesTo": "", "percentages": "", "computedValue": "",
                           "animationType": "", "styleDeclaration": [], "logicalPropertyGroup": ""}
        props[name].update({k: v for k, v in extra.items() if k != "name"})
    aliases = overrides.get("aliases", {})  # alias -> canonical
    forced_shorthands = overrides.get("shorthands", {})  # name -> [longhands]
    forced_inherited = set(overrides.get("inherited", []))

    order.sort()
    ids = {name: i + 2 for i, name in enumerate(order)}  # 0 Invalid, 1 Variable

    def longhands_of(name):
        if name in forced_shorthands:
            return forced_shorthands[name]
        entry = props[name]
        refs = [r for r in LONGHAND_REF.findall(entry["value"]) if r in props and r != name]
        seen = []
        for r in refs:
            if r not in seen:
                seen.append(r)
        return seen

    # Keywords: identifiers from every grammar, plus overrides.
    keywords = set(overrides.get("keywords", []))
    for name in order:
        grammar = props[name]["value"] + " | " + " | ".join(props[name]["newValues"])
        grammar_no_types = re.sub(r"<[^>]*>", " ", grammar)
        grammar_no_funcs = re.sub(r"[a-z-]+\(", " ", grammar_no_types)
        for m in re.finditer(r"(?<![\w-])(-?[a-zA-Z][a-zA-Z0-9-]*)(?![\w-])", grammar_no_funcs):
            kw = m.group(1).lower()
            if kw in ("and", "or", "not") or len(kw) > 40:
                continue
            keywords.add(kw)
    keywords = sorted(keywords)

    # --- property_ids.h -------------------------------------------------------
    out = [header("gen_css_properties.py", "third_party/webref/css/*.json"), "#pragma once", "",
           "#include <cstddef>", "#include <cstdint>", "#include <string_view>", "",
           "namespace web::css {", "",
           "// One entry per CSS property known to the engine. Order is alphabetical by",
           "// name and stable across builds of the same webref snapshot; never persist ids.",
           "enum class PropertyId : uint16_t {", "  Invalid = 0,",
           "  Variable = 1,  // any custom property (--*)"]
    for name in order:
        out.append("  %s = %d,  // %s" % (to_pascal(name), ids[name], name))
    out.append("  kLast = %d" % (len(order) + 1))
    out.append("};")
    out.append("")
    out.append("constexpr size_t kPropertyCount = %d;  // including Invalid and Variable" % (len(order) + 2))
    out.append("")
    out.append("enum class AnimationType : uint8_t { Discrete, ByComputedValue, Length, Number, Color, Repeatable, NotAnimatable };")
    out.append("")
    out.append("struct PropertyMeta {")
    out.append("  const char* name;")
    out.append("  PropertyId id;")
    out.append("  bool inherited;")
    out.append("  bool shorthand;")
    out.append("  bool logical;            // member of a logical property group")
    out.append("  AnimationType animation;")
    out.append("  const char* initial;     // initial value as written in the spec")
    out.append("  const char* grammar;     // value definition syntax (for @supports and tooling)")
    out.append("  const char* appliesTo;")
    out.append("  const char* percentages;")
    out.append("  const char* spec;        // webref file stem, e.g. css-backgrounds")
    out.append("  const PropertyId* longhands;  // null-terminated (Invalid) list for shorthands")
    out.append("};")
    out.append("")
    out.append("// Defined in css/property_registry.cpp using property_table.inc.")
    out.append("const PropertyMeta& propertyMeta(PropertyId id);")
    out.append("std::string_view propertyName(PropertyId id);")
    out.append("// Resolves a (lowercased or not) property name, including aliases such as")
    out.append("// -webkit-border-radius. Returns Invalid for unknown names and Variable for --*.")
    out.append("PropertyId propertyIdFromName(std::string_view name);")
    out.append("PropertyId propertyIdFromName(std::u16string_view name);")
    out.append("")
    out.append("}  // namespace web::css")
    write_if_changed(os.path.join(args.out_dir, "css", "property_ids.h"), "\n".join(out) + "\n")

    # --- property_table.inc ---------------------------------------------------
    def anim(entry):
        a = entry["animationType"].lower()
        if "not animatable" in a:
            return "NotAnimatable"
        if "discrete" in a:
            return "Discrete"
        if "repeatable" in a:
            return "Repeatable"
        if "color" in a:
            return "Color"
        if "length" in a:
            return "Length"
        if "number" in a:
            return "Number"
        return "ByComputedValue"

    out = [header("gen_css_properties.py", "third_party/webref/css/*.json"),
           "// Included by css/property_registry.cpp inside namespace web::css.", ""]
    for name in order:
        lh = longhands_of(name)
        if lh:
            out.append("static const PropertyId kLonghands_%s[] = {%s, PropertyId::Invalid};" % (
                to_pascal(name), ", ".join("PropertyId::" + to_pascal(l) for l in lh)))
    out.append("")
    out.append("static const PropertyMeta kPropertyTable[] = {")
    out.append('  {"", PropertyId::Invalid, false, false, false, AnimationType::NotAnimatable, "", "", "", "", "", nullptr},')
    out.append('  {"--*", PropertyId::Variable, true, false, false, AnimationType::Discrete, "", "<declaration-value>?", "all elements", "n/a", "css-variables", nullptr},')
    for name in order:
        e = props[name]
        lh = longhands_of(name)
        grammar = e["value"]
        if e["newValues"]:
            grammar = " | ".join([grammar] + e["newValues"]) if grammar else " | ".join(e["newValues"])
        inherited = name in forced_inherited or e["inherited"].strip().lower().startswith("yes")
        logical = bool(e["logicalPropertyGroup"])
        out.append("  {%s, PropertyId::%s, %s, %s, %s, AnimationType::%s, %s, %s, %s, %s, %s, %s}," % (
            c_string(name), to_pascal(name), "true" if inherited else "false", "true" if lh else "false",
            "true" if logical else "false", anim(e), c_string(e["initial"]), c_string(grammar),
            c_string(e["appliesTo"]), c_string(e["percentages"]), c_string(e["spec"]),
            ("kLonghands_" + to_pascal(name)) if lh else "nullptr"))
    out.append("};")
    out.append("")
    out.append("// Alias names resolved by propertyIdFromName.")
    out.append("static const struct { const char* alias; PropertyId id; } kPropertyAliases[] = {")
    for alias, canonical in sorted(aliases.items()):
        if canonical in ids:
            out.append("  {%s, PropertyId::%s}," % (c_string(alias), to_pascal(canonical)))
    out.append("};")
    write_if_changed(os.path.join(args.out_dir, "css", "property_table.inc"), "\n".join(out) + "\n")

    # --- keyword_ids.h / keyword_table.inc ------------------------------------
    out = [header("gen_css_properties.py", "third_party/webref/css/*.json"), "#pragma once", "",
           "#include <cstdint>", "#include <string_view>", "", "namespace web::css {", "",
           "// Every identifier that appears in a property value grammar. Keyword values in",
           "// ComputedStyle and parsed values use this enum; unknown idents are None.",
           "enum class Keyword : uint16_t {", "  None = 0,"]
    for i, kw in enumerate(keywords):
        out.append("  %s = %d,  // %s" % (to_pascal(kw), i + 1, kw))
    out.append("  kLast = %d" % len(keywords))
    out.append("};")
    out.append("")
    out.append("constexpr size_t kKeywordCount = %d;" % (len(keywords) + 1))
    out.append("std::string_view keywordName(Keyword k);")
    out.append("Keyword keywordFromName(std::string_view lowercaseName);")
    out.append("Keyword keywordFromName(std::u16string_view name);  // ASCII case-insensitive")
    out.append("")
    out.append("}  // namespace web::css")
    write_if_changed(os.path.join(args.out_dir, "css", "keyword_ids.h"), "\n".join(out) + "\n")

    out = [header("gen_css_properties.py", "third_party/webref/css/*.json"),
           "// Included by css/property_registry.cpp inside namespace web::css.",
           "static const char* const kKeywordNames[] = {", '  "",']
    for kw in keywords:
        out.append("  %s," % c_string(kw))
    out.append("};")
    write_if_changed(os.path.join(args.out_dir, "css", "keyword_table.inc"), "\n".join(out) + "\n")


if __name__ == "__main__":
    main()
