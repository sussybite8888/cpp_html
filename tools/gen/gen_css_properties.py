"""Generates the CSS property registry from webref css/*.json.

Outputs (under <out>/css/):
  property_ids.h        enum class PropertyId (one per longhand/shorthand, plus
                        Invalid and Variable for custom properties), kPropertyCount,
                        and the PropertyMeta struct used by property_table.inc.
  property_table.inc    one PropertyMeta initializer per property, in enum order,
                        plus the alias table.
  keyword_ids.h         enum class Keyword: every identifier that appears in any
                        property value grammar or named production (plus
                        overrides), for fast keyword parsing and ComputedStyle.
  keyword_table.inc     keyword names in enum order.
  value_productions.inc named productions ({name, syntax}) from the webref
                        `values` arrays: every entry of type `type` or
                        `function` that has a `value`, e.g. "<line-style>".

Rules (ARCHITECTURE.md section 7):
  * Duplicate property names across specs are merged: the entry with a `value`
    grammar is the base definition and `newValues` from other specs are
    appended with " | ".
  * A name with webref `legacyAliasOf` (or listed under the overrides'
    `aliases`) produces ONLY an alias-table entry, never a PropertyId, unless
    the overrides' `add` list defines it as a real (Blink-only) property.
  * Longhand lists come only from webref `longhands` or the overrides'
    `shorthands`, never from <'x'> references inside a grammar.
  * PropertyMeta::enabled is the Chrome-shipped set. When
    src/css/properties/chrome_properties.json exists, a property is enabled
    iff Chrome supports it; otherwise it is enabled unless the overrides'
    `disabled` list names it.

Extra modes (no files are required to exist beyond the usual inputs):
  --check      list Chrome-supported names (chrome_properties.json) that have no
               grammar; Blink-only properties need an `add` entry. Exit 1 when
               any is missing.
  --self-test  generate into --out-dir, then verify the generated tables
               (no alias in the enum, -webkit-flex-basis -> FlexBasis, ...).

tools/gen/css_property_overrides.json keys: remove, add, append, aliases, shorthands,
inherited, keywords, disabled, productions.
"""

import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir

from genlib import (c_string, header, parse_args, read_json, read_text, to_pascal,
                    write_if_changed)

EMPTY_ENTRY = {"value": "", "newValues": [], "initial": "", "inherited": "", "appliesTo": "",
               "percentages": "", "computedValue": "", "animationType": "", "styleDeclaration": [],
               "logicalPropertyGroup": "", "legacyAliasOf": "", "longhands": []}
COPY_KEYS = ("initial", "inherited", "appliesTo", "percentages", "computedValue", "animationType",
             "logicalPropertyGroup")
SPEC_LEVEL = re.compile(r"-(\d+)$")


def spec_level(spec):
    """css-color-5 -> 5; css-color -> 0 (unnumbered levels are the oldest)."""
    m = SPEC_LEVEL.search(spec)
    return int(m.group(1)) if m else 0


def new_entry(name, spec):
    e = dict(EMPTY_ENTRY)
    e["newValues"] = []
    e["styleDeclaration"] = []
    e["longhands"] = []
    e["name"] = name
    e["spec"] = spec
    return e


def load_webref(css_dir):
    """Returns (props, order, productions) merged over every webref css/*.json."""
    props = {}
    order = []
    productions = {}  # name -> (level, spec, syntax)
    nested = {}       # productions found nested in other definitions (top-level definitions win)
    for path in sorted(glob.glob(os.path.join(css_dir, "*.json"))):
        data = read_json(path)
        spec = os.path.basename(path)[:-5]
        for p in data.get("properties", []):
            name = p["name"]
            if name not in props:
                props[name] = new_entry(name, spec)
                order.append(name)
            entry = props[name]
            if p.get("value") and not entry["value"]:
                entry["value"] = p["value"]
                entry["spec"] = spec
                for k in COPY_KEYS:
                    if p.get(k):
                        entry[k] = p[k]
            if p.get("newValues"):
                entry["newValues"].append(p["newValues"])
            for k in COPY_KEYS:
                if not entry[k] and p.get(k):
                    entry[k] = p[k]
            for s in p.get("styleDeclaration", []):
                if s not in entry["styleDeclaration"]:
                    entry["styleDeclaration"].append(s)
            if p.get("legacyAliasOf") and not entry["legacyAliasOf"]:
                entry["legacyAliasOf"] = p["legacyAliasOf"]
            if p.get("longhands") and not entry["longhands"]:
                entry["longhands"] = list(p["longhands"])
        for v in data.get("values", []):
            if v.get("type") in ("type", "function") and v.get("value"):
                key = v["name"]
                level = spec_level(spec)
                old = productions.get(key)
                # The highest spec level wins (css-color-5 over css-color); ties keep the first.
                if old is None or level > old[0]:
                    productions[key] = (level, spec, " ".join(v["value"].split()))
        # Productions defined inside a property or another production (translate(), circle(), <grid-line>,
        # <cursor-image>, ...): webref nests them under the definition that introduces them.
        for v in data.get("values", []):
            collect_nested(v.get("values", []), spec, nested)
        for p in data.get("properties", []):
            collect_nested(p.get("values", []), spec, nested)
    for key, value in nested.items():
        if key not in productions:
            productions[key] = value
    return props, order, productions


NESTED_NAME = re.compile(r"^(<[a-z0-9-]+(\(\))?>|[a-zA-Z0-9-]+\(\))$")


def collect_nested(values, spec, out):
    for v in values:
        name = v.get("name", "")
        value = " ".join(v.get("value", "").split())
        if value and NESTED_NAME.match(name) and value != name:
            out.setdefault(name, (spec_level(spec), spec, value))
        collect_nested(v.get("values", []), spec, out)


def load_chrome_properties(path):
    """Returns the set of property names Chrome supports, or None when the probe file is absent.

    The probe (tools/chrome/probe_properties.mjs) is JSON in one of these shapes:
      {"supported": ["color", ...]}                       names Chrome supports
      {"properties": ["color", ...]}                      same, as a list of names
      {"properties": [{"name": "color", "supported": true}, ...]}
      {"properties": {"color": {"supported": true}, ...}} or {"properties": {"color": true}}
    plus an optional "computed" list (getComputedStyle names), which counts as supported.
    """
    if not os.path.exists(path):
        return None
    data = read_json(path)
    names = set()

    def add_from(container):
        if isinstance(container, list):
            for item in container:
                if isinstance(item, str):
                    names.add(item)
                elif isinstance(item, dict) and item.get("name") and item.get("supported", True):
                    names.add(item["name"])
        elif isinstance(container, dict):
            for key, val in container.items():
                if isinstance(val, dict):
                    if val.get("supported", True):
                        names.add(key)
                elif val:
                    names.add(key)

    if isinstance(data, list):
        add_from(data)
    else:
        for key in ("supported", "properties", "computed"):
            if key in data:
                add_from(data[key])
    return names


GRAMMAR_REF = re.compile(r"<('?)([a-zA-Z0-9-]+(?:\(\))?)'?(?:\s*\[[^\]]*\])?>")


def unresolved_references(source_dir, productions, ids, grammar_of, resolve_alias, enabled):
    """(where, reference) for every <type> or <'property'> an enabled grammar reaches that nothing defines.

    Mirrors ValueGrammar::unresolvedReferences(): the basic types are the kNatives names of value_grammar.cpp."""
    natives = set(re.findall(r'\{"([a-z0-9()-]+)", Native::', read_text(
        os.path.join(source_dir, "src", "css", "values", "value_grammar.cpp"))))
    out, seen = [], set()
    pending = [(n, grammar_of(n)) for n in enabled]
    while pending:
        where, syntax = pending.pop()
        for quoted, name in GRAMMAR_REF.findall(syntax):
            if quoted:
                target = resolve_alias(name)
                if target not in ids:
                    out.append((where, "<'%s'>" % name))
                continue
            if name in natives:
                continue
            key = "<%s>" % name if "<%s>" % name in productions else name
            if key not in productions:
                out.append((where, "<%s>" % name))
            elif key not in seen:
                seen.add(key)
                pending.append((key, productions[key][2]))
    return sorted(set(out))


def main():
    def extra(parser):
        parser.add_argument("--check", action="store_true", help="list Chrome-supported names lacking a grammar")
        parser.add_argument("--self-test", action="store_true", help="generate and verify the generated tables")

    if "--check" in sys.argv and "--source-dir" not in sys.argv:
        # `gen_css_properties.py --check` alone checks this checkout (nothing is written in --check mode).
        sys.argv += ["--source-dir", os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")),
                     "--out-dir", os.devnull]
    args = parse_args("Generate the CSS property registry", extra)
    css_dir = os.path.join(args.source_dir, "third_party", "webref", "css")
    overrides = read_json(os.path.join(args.source_dir, "tools", "gen", "css_property_overrides.json"))
    chrome = load_chrome_properties(os.path.join(args.source_dir, "src", "css", "properties", "chrome_properties.json"))

    props, order, productions = load_webref(css_dir)
    # Productions webref lacks or that Chrome parses differently (overrides win over webref).
    for name, syntax in overrides.get("productions", {}).items():
        productions[name] = (99, "override", " ".join(syntax.split()))

    # --- overrides ----------------------------------------------------------
    removed = set(overrides.get("remove", []))
    order = [n for n in order if n not in removed]
    added = set()
    for extra_entry in overrides.get("add", []):
        name = extra_entry["name"]
        added.add(name)
        if name not in props:
            order.append(name)
            props[name] = new_entry(name, "override")
        for k, v in extra_entry.items():
            if k != "name":
                props[name][k] = v
        props[name]["legacyAliasOf"] = ""  # an `add` entry is a real property, never an alias
        # A grammar given by `add` replaces webref's; a stale webref longhand list must not survive.
        if "longhands" not in extra_entry:
            props[name]["longhands"] = []

    # Blink-only alternatives appended to a property's grammar (-webkit-fill-available, -webkit-center, ...).
    for name, extra in overrides.get("append", {}).items():
        if name in props:
            props[name]["newValues"].append(extra)

    # Alias table: webref legacyAliasOf plus the overrides' aliases (overrides win).
    alias_of = {}
    for name in order:
        target = props[name]["legacyAliasOf"]
        if target and name not in added:
            alias_of[name] = target
    for alias, canonical in overrides.get("aliases", {}).items():
        if alias not in added:
            alias_of[alias] = canonical

    def resolve_alias(name):
        seen = set()
        while name in alias_of and name not in seen:
            seen.add(name)
            name = alias_of[name]
        return name

    order = [n for n in order if n not in alias_of]
    order.sort()
    ids = {name: i + 2 for i, name in enumerate(order)}  # 0 Invalid, 1 Variable
    pascal = {}
    for name in order:
        p = to_pascal(name)
        if p in pascal.values():
            raise SystemExit("error: PropertyId name collision on %s (%s)" % (name, p))
        pascal[name] = p
    aliases = {a: resolve_alias(a) for a in alias_of}
    aliases = {a: c for a, c in aliases.items() if c in ids and a != c}
    dropped_aliases = sorted(a for a in alias_of if a not in aliases)
    if dropped_aliases:
        sys.stderr.write("note: aliases with unknown target ignored: %s\n" % ", ".join(dropped_aliases))

    forced_shorthands = overrides.get("shorthands", {})  # name -> [longhands]
    forced_inherited = set(overrides.get("inherited", []))
    disabled = set(overrides.get("disabled", []))
    unknown = sorted(n for n in (list(forced_shorthands) + list(forced_inherited) + list(disabled)) if n not in ids)
    if unknown:
        sys.stderr.write("note: overrides name unknown properties: %s\n" % ", ".join(unknown))

    def longhands_of(name):
        """Webref `longhands` or the overrides' list, never <'x'> references in the grammar."""
        raw = forced_shorthands[name] if name in forced_shorthands else props[name]["longhands"]
        out = []
        for l in raw:
            l = resolve_alias(l)
            if l in ids and l != name and l not in out:
                out.append(l)
        return out

    def is_shorthand(name):
        return name in forced_shorthands or bool(props[name]["longhands"])

    def grammar_of(name):
        e = props[name]
        grammar = e["value"]
        if e["newValues"]:
            grammar = " | ".join([grammar] + e["newValues"]) if grammar else " | ".join(e["newValues"])
        return grammar

    def enabled_of(name):
        if chrome is not None:
            # Chrome may ship only a legacy name of the property (font-stretch for font-width).
            return name in chrome or any(c == name and a in chrome for a, c in aliases.items())
        return name not in disabled

    # --- --check --------------------------------------------------------------
    if args.check:
        if chrome is None:
            print("gen_css_properties --check: src/css/properties/chrome_properties.json is absent; nothing to check")
            return
        missing = sorted(n for n in chrome
                         if not n.startswith("--") and n not in aliases
                         and (n not in props or n not in ids or not grammar_of(n)))
        # Shorthands whose grammar is empty but that have longhands are fine (the longhands carry grammars).
        missing = [n for n in missing if not (n in ids and is_shorthand(n))]
        for n in missing:
            print("missing grammar: %s (add an `add` entry with its Blink grammar)" % n)
        print("gen_css_properties --check: %d Chrome-supported name(s) lack a grammar" % len(missing))
        unresolved = unresolved_references(args.source_dir, productions, ids, grammar_of, resolve_alias,
                                           sorted(n for n in chrome if n in ids))
        for n, ref in unresolved:
            print("unresolved reference: %s in %s (add it to the overrides' `productions`)" % (ref, n))
        print("gen_css_properties --check: %d unresolved grammar reference(s)" % len(unresolved))
        sys.exit(1 if missing or unresolved else 0)

    # Keywords: identifiers from every grammar and named production, plus overrides.
    keywords = set(overrides.get("keywords", []))

    def harvest(text):
        text = re.sub(r"<[^>]*>", " ", text)
        text = re.sub(r"[a-z-]+\(", " ", text)
        for m in re.finditer(r"(?<![\w-])(-?[a-zA-Z][a-zA-Z0-9-]*)(?![\w-])", text):
            kw = m.group(1).lower()
            if kw in ("and", "or", "not") or len(kw) > 40:
                continue
            keywords.add(kw)

    for name in order:
        harvest(props[name]["value"] + " | " + " | ".join(props[name]["newValues"]))
    for _, (_, _, syntax) in productions.items():
        harvest(syntax)
    keywords = sorted(keywords)

    src_desc = "third_party/webref/css/*.json"

    # --- property_ids.h -------------------------------------------------------
    out = [header("gen_css_properties.py", src_desc), "#pragma once", "",
           "#include <cstddef>", "#include <cstdint>", "#include <string_view>", "",
           "namespace web::css {", "",
           "// One entry per CSS property known to the engine. Order is alphabetical by",
           "// name and stable across builds of the same webref snapshot; never persist ids.",
           "// Legacy aliases (-webkit-flex-basis, word-wrap, ...) have no id: they resolve",
           "// through the alias table in propertyIdFromName.",
           "enum class PropertyId : uint16_t {", "  Invalid = 0,",
           "  Variable = 1,  // any custom property (--*)"]
    for name in order:
        out.append("  %s = %d,  // %s" % (pascal[name], ids[name], name))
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
    out.append("  bool enabled;            // shipped by Chrome (chrome_properties.json) or not in the overrides' `disabled` list")
    out.append("  AnimationType animation;")
    out.append("  const char* initial;     // initial value as written in the spec")
    out.append("  const char* grammar;     // value definition syntax (for @supports and tooling)")
    out.append("  const char* appliesTo;")
    out.append("  const char* percentages;")
    out.append("  const char* spec;        // webref file stem, e.g. css-backgrounds")
    out.append("  const PropertyId* longhands;  // Invalid-terminated list for shorthands, else null")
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

    out = [header("gen_css_properties.py", src_desc),
           "// Included by css/property_registry.cpp inside namespace web::css.", ""]
    for name in order:
        if is_shorthand(name):
            lh = longhands_of(name)
            out.append("static const PropertyId kLonghands_%s[] = {%s};" % (
                pascal[name], ", ".join(["PropertyId::" + pascal[l] for l in lh] + ["PropertyId::Invalid"])))
    out.append("")
    out.append("static const PropertyMeta kPropertyTable[] = {")
    out.append('  {"", PropertyId::Invalid, false, false, false, false, AnimationType::NotAnimatable, "", "", "", "", "", nullptr},')
    out.append('  {"--*", PropertyId::Variable, true, false, false, true, AnimationType::Discrete, "", "<declaration-value>?", "all elements", "n/a", "css-variables", nullptr},')
    for name in order:
        e = props[name]
        inherited = name in forced_inherited or e["inherited"].strip().lower().startswith("yes")
        logical = bool(e["logicalPropertyGroup"])
        short = is_shorthand(name)
        out.append("  {%s, PropertyId::%s, %s, %s, %s, %s, AnimationType::%s, %s, %s, %s, %s, %s, %s}," % (
            c_string(name), pascal[name], "true" if inherited else "false", "true" if short else "false",
            "true" if logical else "false", "true" if enabled_of(name) else "false", anim(e),
            c_string(e["initial"]), c_string(grammar_of(name)), c_string(e["appliesTo"]),
            c_string(e["percentages"]), c_string(e["spec"]),
            ("kLonghands_" + pascal[name]) if short else "nullptr"))
    out.append("};")
    out.append("")
    out.append("// Alias names (sorted by name) resolved by propertyIdFromName; they own no PropertyId.")
    out.append("static const struct { const char* alias; PropertyId id; } kPropertyAliases[] = {")
    for alias in sorted(aliases):
        out.append("  {%s, PropertyId::%s}," % (c_string(alias), pascal[aliases[alias]]))
    out.append("};")
    out.append("static constexpr size_t kPropertyAliasCount = %d;" % len(aliases))
    write_if_changed(os.path.join(args.out_dir, "css", "property_table.inc"), "\n".join(out) + "\n")

    # --- keyword_ids.h / keyword_table.inc ------------------------------------
    out = [header("gen_css_properties.py", src_desc), "#pragma once", "",
           "#include <cstddef>", "#include <cstdint>", "#include <string_view>", "", "namespace web::css {", "",
           "// Every identifier that appears in a property value grammar or named production.",
           "// Keyword values in ComputedStyle and parsed values use this enum. Unknown idents are Invalid,",
           "// like PropertyId::Invalid and Blink's CSSValueID::kInvalid; the `none` keyword is Keyword::None.",
           "enum class Keyword : uint16_t {", "  Invalid = 0,"]
    # Seeded with the reserved enumerators so no keyword can collide with them.
    kw_names = {"Invalid": None, "kLast": None}
    for i, kw in enumerate(keywords):
        p = to_pascal(kw)
        if p in kw_names:  # two spellings collapse to one identifier (e.g. "a-b" and "ab"): disambiguate
            p = "%s_%d" % (p, i + 1)
        kw_names[p] = kw
        out.append("  %s = %d,  // %s" % (p, i + 1, kw))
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

    out = [header("gen_css_properties.py", src_desc),
           "// Included by css/property_registry.cpp inside namespace web::css.",
           "static const char* const kKeywordNames[] = {", '  "",']
    for kw in keywords:
        out.append("  %s," % c_string(kw))
    out.append("};")
    write_if_changed(os.path.join(args.out_dir, "css", "keyword_table.inc"), "\n".join(out) + "\n")

    # --- value_productions.inc -------------------------------------------------
    out = [header("gen_css_properties.py", src_desc),
           "// Included by css/values/value_grammar.cpp inside namespace web::css.",
           "// Named productions of the value definition syntax, sorted by name (binary search).",
           "// Names keep their spelling: \"<line-style>\" for types, \"rgb()\" or \"<rgb()>\" for functions as",
           "// webref writes them. When several spec levels define a name, the highest level wins.",
           "static const struct { const char* name; const char* syntax; } kValueProductions[] = {"]
    for name in sorted(productions):
        out.append("  {%s, %s}," % (c_string(name), c_string(productions[name][2])))
    out.append("};")
    out.append("static constexpr size_t kValueProductionCount = %d;" % len(productions))
    write_if_changed(os.path.join(args.out_dir, "css", "value_productions.inc"), "\n".join(out) + "\n")

    if args.self_test:
        self_test(args.out_dir, props, added, aliases, productions)


def self_test(out_dir, props, added, aliases, productions):
    """Verifies the generated files (the generator's own acceptance test)."""
    failures = []
    ids_h = read_text(os.path.join(out_dir, "css", "property_ids.h"))
    table = read_text(os.path.join(out_dir, "css", "property_table.inc"))
    enum_names = set(re.findall(r"^  \w+ = \d+,  // (\S+)$", ids_h, re.M))
    alias_table = dict(re.findall(r'^  \{"([^"]+)", PropertyId::(\w+)\},$', table.split("kPropertyAliases")[1], re.M))

    # 1. No legacyAliasOf name appears in the PropertyId enum (unless an `add` entry defines it).
    legacy = [n for n, e in props.items() if e["legacyAliasOf"] and n not in added]
    for name in legacy:
        if name in enum_names:
            failures.append("legacyAliasOf name %s has a PropertyId" % name)
        if name not in alias_table:
            failures.append("legacyAliasOf name %s is missing from the alias table" % name)
    if len(legacy) < 50:
        failures.append("expected at least 50 legacyAliasOf names, saw %d" % len(legacy))
    # 2. -webkit-flex-basis resolves to FlexBasis.
    if alias_table.get("-webkit-flex-basis") != "FlexBasis":
        failures.append("-webkit-flex-basis -> %r, expected FlexBasis" % alias_table.get("-webkit-flex-basis"))
    # 3. Aliases never shadow a real property; targets exist.
    for a, target in alias_table.items():
        if a in enum_names:
            failures.append("alias %s is also a PropertyId" % a)
    # 4. No shorthand gets longhands from grammar references: -webkit-flex-basis would have become Width.
    if "kLonghands_Width" in table:
        failures.append("unexpected longhand list for width")
    # 5. Blink-only additions are real properties.
    for name in ("-webkit-box-align", "-webkit-box-pack", "-webkit-box-reflect", "-webkit-mask-box-image"):
        if name in added and name not in enum_names:
            failures.append("%s is an `add` entry but has no PropertyId" % name)
    # 6. value_productions.inc covers the webref types.
    vp = read_text(os.path.join(out_dir, "css", "value_productions.inc"))
    if '{"<line-style>"' not in vp:
        failures.append("<line-style> missing from value_productions.inc")
    # 8. Keyword enumerators are unique, the sentinel is Invalid = 0, and `none` is Keyword::None.
    kw_h = read_text(os.path.join(out_dir, "css", "keyword_ids.h"))
    kw_enumerators = re.findall(r"^  (\w+) = \d+,", kw_h, re.M)
    dupes = sorted({n for n in kw_enumerators if kw_enumerators.count(n) > 1})
    if dupes:
        failures.append("duplicate Keyword enumerators: %s" % ", ".join(dupes))
    if not re.search(r"^  Invalid = 0,", kw_h, re.M):
        failures.append("Keyword::Invalid = 0 sentinel missing")
    if not re.search(r"^  None = \d+,  // none$", kw_h, re.M):
        failures.append("the `none` keyword is not Keyword::None")
    # 7. every shorthand longhand list refers to existing ids.
    for m in re.finditer(r"kLonghands_(\w+)\[\] = \{([^}]*)\}", table):
        for ref in re.findall(r"PropertyId::(\w+)", m.group(2)):
            if ref != "Invalid" and (" %s = " % ref) not in ids_h:
                failures.append("kLonghands_%s references unknown %s" % (m.group(1), ref))
    if failures:
        for f in failures:
            sys.stderr.write("self-test FAILED: %s\n" % f)
        sys.exit(1)
    print("gen_css_properties self-test: ok (%d legacy aliases, %d aliases, %d productions)" % (
        len(legacy), len(alias_table), len(productions)))


if __name__ == "__main__":
    main()
