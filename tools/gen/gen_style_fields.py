"""Generates the ComputedStyle field groups, accessors, builder dispatch and
computed-value defaults from src/style/fields/*.json (docs/design/style.md §2).

Invoked through cpp_html_add_generator (registered from src/style/CMakeLists.txt):
    python3 -I tools/gen/gen_style_fields.py --source-dir <repo> --out-dir <build>/generated/generated

Reads the generated css registry (css/property_ids.h, css/property_table.inc,
css/keyword_ids.h under --out-dir) and writes:
    style/computed_style_base.h      enums, group structs, ComputedStyleBase,
                                     ComputedStyleBuilderBase, diffFields, keyword tables,
                                     declarations of the hand-written custom functions
    style/computed_style_base.cpp    keyword <-> enum tables, initial instances, diffFields
    style/style_builder_generated.inc   applyInitial/applyInherit/applyValue per longhand
    style/computed_value_generated.inc  default computed values per longhand
    style/computed_enumeration.inc   getComputedStyle enumeration order (CSSOM §9): the longhands Chrome lists
                                     (src/css/properties/chrome_properties.json "computed"), unprefixed names
                                     alphabetically, then -webkit- names alphabetically (Chrome 156)

Field file schema: a group object, or {"groups": [group, ...]} (one file per owning package).
    group:    "group" (camelCase; struct <Pascal>Data, member <group>_), "inherited" (bool),
              "rare" (bool, documentation only: every group starts as a shared default instance),
              "includes" ([header]), "enums" ({Name: [keyword, ...]} or
              {Name: {"externalType": "gfx::WritingMode", "values": [keyword, ...]}}), "fields".
    field:    "name" (C++ accessor; setter set<Name>), "property" (CSS longhand, optional), "type",
              "initial" (C++ expression), "converter" (keyword, length, lengthSizing, lengthMaxSizing,
              lengthOrAuto, lengthSize, borderWidth, number, float, integer, integerOrAuto, time,
              angle, color, image, customIdent, string, value, custom), "computed" (default |
              custom), "diff" (reattach, layout, positioned, paint, composite, overflow, text,
              zindex, none), "internal" (not a CSS property), "virtual" (no storage: the property is
              applied by custom code into another field, e.g. font-* into fontDescription),
              "customInherit" (custom applyInitial/applyInherit), "equality" (false: excluded from
              operator==, e.g. caches; implies a mutable member), "range" ([min, max] clamp for
              number converters).
Enumerators are the PascalCase keyword names (gfx::WritingMode::VerticalRl for vertical-rl).
A property without a field is stored generically (GenericValueMap in the built-in generic group).
Built-in groups (style-cascade): `generic` (generic values, custom properties) and the engine's own state
(`engineInherited`: effective zoom, applied text decorations; `engine`: explicit inheritance and attr()
dependence for the matched-properties cache, forced stacking contexts, the document element flag).
Errors: unknown/alias/shorthand property names, a keyword missing from css::Keyword, a field whose
group's inheritance differs from the property's (it would inherit wrongly), and a property defined by
more than one field (any file) when the property is enabled.
Generated per longhand with a field: applyInitial/applyInherit/applyValue (an invalid value applies
`unset`: inherit for inherited properties when there is a parent, else initial), the default
computed value, and the field comparison behind propertyEqual() (transitions, tests).
"""

import glob
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # -I drops the script dir
import genlib  # noqa: E402

SCRIPT = "gen_style_fields.py"

CONVERTERS = {
    # converter: (builder function, default computed helper or None)
    "keyword": (None, "computedKeyword(keywordFor(style.{g}()))"),
    "length": ("convertLength", "computedLength(style.{g}(), ctx)"),
    "lengthSizing": ("convertLengthSizing", "computedLength(style.{g}(), ctx)"),
    "lengthMaxSizing": ("convertLengthMaxSizing", "computedLength(style.{g}(), ctx)"),
    "lengthOrAuto": ("convertLengthOrAuto", "computedLength(style.{g}(), ctx)"),
    "lengthSize": ("convertLengthSize", "computedLengthSize(style.{g}(), ctx)"),
    "borderWidth": ("convertBorderWidth", "computedPixels(style.{g}(), ctx)"),
    "number": ("convertNumber", "computedNumber(style.{g}())"),
    "float": ("convertNumber", "computedNumber(style.{g}())"),
    "integer": ("convertInteger", "computedInteger(style.{g}())"),
    "integerOrAuto": ("convertIntegerOrAuto", "computedIntegerOrAuto(style.{g}())"),
    "time": ("convertTime", "computedTime(style.{g}())"),
    "angle": ("convertAngle", "computedAngle(style.{g}())"),
    "color": ("convertColor", "computedColor(style.{g}(), style)"),
    "image": ("convertImage", "computedImage(style.{g}().get())"),
    "customIdent": ("convertCustomIdent", "computedCustomIdent(style.{g}())"),
    "string": ("convertString", "computedString(style.{g}())"),
    "value": ("convertValue", "computedStoredValue(style.{g}())"),
    "custom": (None, None),
}
DIFFS = {
    "reattach": ["reattach"], "layout": ["layout"], "positioned": ["positionedMovementOnly"],
    "paint": ["paint"], "composite": ["composite"], "overflow": ["visualOverflow"],
    "text": ["textOrColor"], "zindex": ["zIndex", "paint"], "none": [],
}
VALUE_TYPES = {"bool", "int", "float", "double", "uint8_t", "uint16_t", "uint32_t", "int32_t",
               "std::optional<int>", "std::optional<float>", "css::Keyword"}

# Built-in storage for properties without a typed field (style.md §2.1) and custom properties.
GENERIC_GROUP = {
    "group": "generic", "inherited": True, "rare": True, "builtin": True,
    "fields": [
        {"name": "genericValues", "type": "GenericValueMap", "initial": "GenericValueMap()",
         "internal": True, "diff": "layout"},
        {"name": "customProperties", "type": "CustomPropertyMap", "initial": "CustomPropertyMap()",
         "internal": True, "diff": "none"},
    ],
}


ENGINE_INHERITED_GROUP = {
    "group": "engineInherited", "inherited": True, "rare": True, "builtin": True,
    "fields": [
        # CSS Viewport 1 §3: the product of the zoom values of the element and its ancestors.
        {"name": "effectiveZoom", "type": "float", "initial": "1", "internal": True, "diff": "layout"},
        # CSS Text Decoration 3 §2.1: the decorations propagated to this box (StyleAdjuster).
        {"name": "appliedTextDecorations", "type": "AppliedTextDecorations", "initial": "AppliedTextDecorations()",
         "internal": True, "diff": "text"},
    ],
}
ENGINE_GROUP = {
    "group": "engine", "inherited": False, "rare": True, "builtin": True,
    "fields": [
        # A non-inherited property took `inherit` (Blink's HasExplicitInheritance): not cacheable by parent identity.
        {"name": "hasExplicitInheritance", "type": "bool", "initial": "false", "internal": True, "diff": "none"},
        # attr() was substituted (Values 5 §7.7): the style depends on the element's attributes.
        {"name": "dependsOnAttributes", "type": "bool", "initial": "false", "internal": True, "diff": "none"},
        # StyleAdjuster: the root, top-layer elements and flex/grid items with a z-index are stacking contexts
        # (ARCHITECTURE.md §10) without a property saying so.
        {"name": "forcesStackingContext", "type": "bool", "initial": "false", "internal": True, "diff": "layout"},
        # The document element's own style (not one of its pseudo-elements).
        {"name": "isDocumentElement", "type": "bool", "initial": "false", "internal": True, "diff": "none"},
    ],
}


def pascal(name):
    return name[:1].upper() + name[1:]


def read_registry(css_dir):
    """Returns (ids: name -> enumerator, meta: enumerator -> dict, aliases: name -> enumerator, keywords)."""
    ids, meta, aliases, keywords = {}, {}, {}, {}
    text = genlib.read_text(os.path.join(css_dir, "property_ids.h"))
    for m in re.finditer(r"^\s+(\w+) = \d+,\s+// (\S+)\s*$", text, re.M):
        ids[m.group(2)] = m.group(1)
    table = genlib.read_text(os.path.join(css_dir, "property_table.inc"))
    for m in re.finditer(r'^\s*\{"([^"]+)", PropertyId::(\w+), (true|false), (true|false), (true|false), '
                         r'(true|false),', table, re.M):
        meta[m.group(2)] = {"name": m.group(1), "inherited": m.group(3) == "true",
                            "shorthand": m.group(4) == "true", "enabled": m.group(6) == "true"}
    for m in re.finditer(r'^\s*\{"([^"]+)", PropertyId::(\w+)\},\s*$', table, re.M):
        aliases[m.group(1)] = m.group(2)
    kw = genlib.read_text(os.path.join(css_dir, "keyword_ids.h"))
    for m in re.finditer(r"^\s+(\w+) = \d+,\s+// (\S+)\s*$", kw, re.M):
        keywords[m.group(2)] = m.group(1)
    if not ids or not meta:
        genlib.die("could not read the css property registry in %s" % css_dir)
    return ids, meta, aliases, keywords


def load_groups(source_dir):
    groups = []
    files = sorted(glob.glob(os.path.join(source_dir, "src", "style", "fields", "*.json")))
    for path in files:
        data = genlib.read_json(path)
        rel = os.path.relpath(path, source_dir)
        for g in data.get("groups", [data] if "group" in data else []):
            g["file"] = rel
            groups.append(g)
    groups.append(dict(GENERIC_GROUP, file="(built-in)"))
    groups.append(dict(ENGINE_INHERITED_GROUP, file="(built-in)"))
    groups.append(dict(ENGINE_GROUP, file="(built-in)"))
    names = [g["group"] for g in groups]
    for n in names:
        if names.count(n) > 1:
            genlib.die("field group %s is defined twice" % n)
    return groups, [os.path.relpath(p, source_dir) for p in files]


class Model:
    def __init__(self, groups, registry):
        self.ids, self.meta, self.aliases, self.keywords = registry
        self.groups = groups
        self.enums = {}       # C++ name -> (keywords, external type or None)
        self.includes = []
        self.by_property = {}  # PropertyId enumerator -> (group, field)
        self.check()

    def enum_keyword(self, enum, kw):
        if kw not in self.keywords:
            genlib.die("enum %s: keyword '%s' is not a css::Keyword" % (enum, kw))
        return self.keywords[kw]

    def check(self):
        seen = {}
        for g in self.groups:
            for inc in g.get("includes", []):
                if inc not in self.includes:
                    self.includes.append(inc)
            for name, spec in g.get("enums", {}).items():
                if name in self.enums:
                    genlib.die("enum %s defined twice" % name)
                if isinstance(spec, dict):
                    values, ext = spec["values"], spec.get("externalType")
                else:
                    values, ext = spec, None
                for kw in values:
                    self.enum_keyword(name, kw)
                self.enums[name] = (values, ext)
        for g in self.groups:
            for f in g["fields"]:
                where = "%s: field %s" % (g["file"], f.get("name"))
                for key in ("name",):
                    if key not in f:
                        genlib.die("%s lacks '%s'" % (where, key))
                conv = f.setdefault("converter", "custom" if f.get("virtual") else None)
                if not f.get("virtual") and ("type" not in f or "initial" not in f):
                    genlib.die("%s needs 'type' and 'initial'" % where)
                f.setdefault("diff", "layout")
                if f["diff"] not in DIFFS:
                    genlib.die("%s: unknown diff '%s'" % (where, f["diff"]))
                f.setdefault("computed", "default")
                if "type" in f:  # an enum declared with externalType is stored as that type
                    e = self.enums.get(f["type"])
                    f["ctype"] = e[1] if e and e[1] else f["type"]
                prop = f.get("property")
                if f.get("internal") or prop is None:
                    f["internal"] = True
                    continue
                if conv not in CONVERTERS:
                    genlib.die("%s: unknown converter '%s'" % (where, conv))
                if prop in self.aliases:
                    genlib.die("%s: '%s' is an alias; use the canonical name" % (where, prop))
                if prop not in self.ids:
                    genlib.die("%s: unknown property '%s'" % (where, prop))
                pid = self.ids[prop]
                m = self.meta.get(pid)
                if m is None or m["shorthand"]:
                    genlib.die("%s: '%s' is not a longhand" % (where, prop))
                if conv == "keyword" and f["type"] not in self.enums:
                    genlib.die("%s: keyword converter needs an enum type from 'enums'" % where)
                if f.get("virtual") and (conv != "custom" or not f.get("customInherit")):
                    genlib.die("%s: virtual fields need converter custom and customInherit" % where)
                if conv == "custom" and f["computed"] == "default":
                    genlib.die("%s: custom converter needs computed: custom" % where)
                if g.get("inherited", False) != m["inherited"]:
                    # An inherited group is shared from the parent: a non-inherited property in it would inherit
                    # (and an inherited one in a non-inherited group would not).
                    genlib.die("%s: group '%s' is %sinherited but '%s' is %sinherited" % (
                        where, g["group"], "" if g.get("inherited") else "non-", prop,
                        "" if m["inherited"] else "non-"))
                if pid in seen:
                    other = seen[pid]
                    msg = "property '%s' is defined by %s and %s" % (prop, other, where)
                    if m["enabled"]:
                        genlib.die(msg)
                    sys.stderr.write("warning: %s (disabled property)\n" % msg)
                    continue
                seen[pid] = where
                f["pid"] = pid
                self.by_property[pid] = (g, f)

    def by_value(self, t):
        return t.endswith("*") or t in VALUE_TYPES or t in self.enums or t in [e[1] for e in self.enums.values() if e[1]]

    def storage_fields(self, g):
        return [f for f in g["fields"] if not f.get("virtual")]


def cpp_enum_type(name, ext):
    return ext if ext else name


def emit_header(model, inputs):
    out = [genlib.header(SCRIPT, "src/style/fields/*.json"), "#pragma once\n"]
    out.append("#include <cstdint>\n#include <memory>\n#include <optional>\n")
    out.append('#include "generated/css/keyword_ids.h"\n#include "generated/css/property_ids.h"\n'
               '#include "style/style_types.h"\n')
    for inc in model.includes:
        if inc != "style/style_types.h":
            out.append('#include "%s"\n' % inc)
    out.append("\nnamespace web::css { class CSSValue; }\n\nnamespace web::style {\n\n")
    out.append("class ComputedStyle;\nclass StyleResolverState;\nstruct ComputedValueContext;\n\n")
    out.append("// --- enums (keyword fields) ---\n")
    for name, (values, ext) in model.enums.items():
        if not ext:
            out.append("enum class %s : uint8_t { %s };\n" % (name, ", ".join(genlib.to_pascal(v) for v in values)))
    out.append("\ntemplate <class E> std::optional<E> enumFromKeyword(css::Keyword);\n")
    for name, (values, ext) in model.enums.items():
        t = cpp_enum_type(name, ext)
        out.append("template <> std::optional<%s> enumFromKeyword<%s>(css::Keyword);\n" % (t, t))
        out.append("css::Keyword keywordFor(%s);\n" % t)
    out.append("""
// Copy-on-write handle to one field group (shared between styles until written).
template <class T>
class DataRef {
 public:
  DataRef() = default;
  explicit DataRef(std::shared_ptr<T> p) : p_(std::move(p)) {}
  const T& operator*() const { return *p_; }
  const T* operator->() const { return p_.get(); }
  T& access() {
    if (p_.use_count() != 1) p_ = std::make_shared<T>(*p_);
    return *p_;
  }
  bool sameAs(const DataRef& o) const { return p_ == o.p_; }
  bool operator==(const DataRef& o) const { return p_ == o.p_ || *p_ == *o.p_; }

 private:
  std::shared_ptr<T> p_;
};

""")
    for g in model.groups:
        sname = pascal(g["group"]) + "Data"
        out.append("// group %s (%s%s) from %s\nstruct %s {\n" % (
            g["group"], "inherited" if g.get("inherited") else "non-inherited",
            ", rare" if g.get("rare") else "", g["file"], sname))
        eq = []
        for f in model.storage_fields(g):
            mut = "mutable " if f.get("equality") is False else ""
            out.append("  %s%s %s = %s;%s\n" % (mut, f["ctype"], f["name"], f["initial"],
                                                ("  // " + f["property"]) if f.get("property") else ""))
            if f.get("equality") is not False:
                eq.append("%s == o.%s" % (f["name"], f["name"]))
        out.append("  bool operator==(const %s& o) const { return %s; }\n};\n\n" % (
            sname, " && ".join(eq) if eq else "true"))
    out.append("class ComputedStyleBase {\n public:\n  ComputedStyleBase();  // initial values (shared default groups)\n")
    out.append("  static const ComputedStyleBase& initialValues();\n\n")
    for g in model.groups:
        for f in model.storage_fields(g):
            rt = f["ctype"] if model.by_value(f["ctype"]) else "const %s&" % f["ctype"]
            out.append("  %s %s() const { return %s_->%s; }\n" % (rt, f["name"], g["group"], f["name"]))
    out.append("\n")
    for g in model.groups:
        out.append("  const %sData& %sData() const { return *%s_; }\n" % (pascal(g["group"]), g["group"], g["group"]))
    out.append("""
  // Inherited groups are taken from `parent`, non-inherited ones are kept.
  void inheritFrom(const ComputedStyleBase& parent);
  void copyNonInheritedFrom(const ComputedStyleBase& other);
  bool inheritedEqual(const ComputedStyleBase& other) const;
  bool nonInheritedEqual(const ComputedStyleBase& other) const;
  bool inheritedDataShared(const ComputedStyleBase& other) const;
  bool operator==(const ComputedStyleBase& other) const { return inheritedEqual(other) && nonInheritedEqual(other); }
  friend StyleDifference diffFields(const ComputedStyleBase& a, const ComputedStyleBase& b);

 protected:
  friend class ComputedStyleBuilderBase;
""")
    for g in model.groups:
        out.append("  DataRef<%sData> %s_;\n" % (pascal(g["group"]), g["group"]))
    out.append("};\n\n// Field-by-field difference classified by each field's `diff`.\n")
    out.append("StyleDifference diffFields(const ComputedStyleBase& a, const ComputedStyleBase& b);\n")
    out.append("// The values of one longhand's field in two styles are equal; hasField is false for properties without a\n"
               "// stored field (generic storage, virtual font fields), which the caller compares by computed value.\n"
               "bool propertyFieldsEqual(css::PropertyId, const ComputedStyleBase&, const ComputedStyleBase&, bool& hasField);\n\n")
    out.append("class ComputedStyleBuilderBase {\n public:\n")
    for g in model.groups:
        for f in model.storage_fields(g):
            rt = f["ctype"] if model.by_value(f["ctype"]) else "const %s&" % f["ctype"]
            n = f["name"]
            out.append("  %s %s() const { return style_->%s_->%s; }\n" % (rt, n, g["group"], n))
            out.append("  void set%s(%s v) { if (!(style_->%s_->%s == v)) style_->%s_.access().%s = std::move(v); }\n" % (
                pascal(n), f["ctype"], g["group"], n, g["group"], n))
    for g in model.groups:
        out.append("  %sData& mutable%sData() { return style_->%s_.access(); }\n" % (
            pascal(g["group"]), pascal(g["group"]), g["group"]))
    out.append("""  const ComputedStyleBase& current() const { return *style_; }

 protected:
  explicit ComputedStyleBuilderBase(std::shared_ptr<ComputedStyleBase> style) : style_(std::move(style)) {}
  std::shared_ptr<ComputedStyleBase> style_;
};

// Hand-written functions for "converter": "custom" / "computed": "custom" fields
// (implemented in src/style/builder/<group>_builder.cpp and computed/<group>_computed.cpp).
namespace builder {
""")
    customs, computeds = [], []
    for pid, (g, f) in sorted(model.by_property.items()):
        if f["converter"] == "custom":
            customs.append("void applyValue%s(StyleResolverState&, const css::CSSValue&);  // %s\n" % (pid, f["property"]))
            if f.get("customInherit"):
                customs.append("void applyInitial%s(StyleResolverState&);\nvoid applyInherit%s(StyleResolverState&);\n" % (pid, pid))
        if f["computed"] == "custom":
            computeds.append("RefPtr<const css::CSSValue> computedValue%s(const ComputedStyle&, const ComputedValueContext&);\n" % pid)
    out.extend(customs)
    out.append("}  // namespace builder\n\n")
    out.extend(computeds)
    out.append("\n}  // namespace web::style\n")
    return "".join(out)


def emit_cpp(model):
    out = [genlib.header(SCRIPT, "src/style/fields/*.json")]
    out.append('#include "generated/style/computed_style_base.h"\n\nnamespace web::style {\n\n')
    for name, (values, ext) in model.enums.items():
        t = cpp_enum_type(name, ext)
        out.append("template <> std::optional<%s> enumFromKeyword<%s>(css::Keyword k) {\n  switch (k) {\n" % (t, t))
        for v in values:
            out.append("    case css::Keyword::%s: return %s::%s;\n" % (model.keywords[v], t, genlib.to_pascal(v)))
        out.append("    default: return std::nullopt;\n  }\n}\n")
        out.append("css::Keyword keywordFor(%s v) {\n  switch (v) {\n" % t)
        for v in values:
            out.append("    case %s::%s: return css::Keyword::%s;\n" % (t, genlib.to_pascal(v), model.keywords[v]))
        out.append("  }\n  return css::Keyword::Invalid;\n}\n\n")
    for g in model.groups:
        s = pascal(g["group"]) + "Data"
        out.append("static const std::shared_ptr<%s>& initial%s() {\n  static const std::shared_ptr<%s> d = std::make_shared<%s>();\n  return d;\n}\n" % (s, s, s, s))
    inits = ", ".join("%s_(initial%sData())" % (g["group"], pascal(g["group"])) for g in model.groups)
    out.append("\nComputedStyleBase::ComputedStyleBase() : %s {}\n\n" % inits)
    out.append("const ComputedStyleBase& ComputedStyleBase::initialValues() {\n  static const ComputedStyleBase* v = new ComputedStyleBase();\n  return *v;\n}\n\n")
    inh = [g for g in model.groups if g.get("inherited")]
    non = [g for g in model.groups if not g.get("inherited")]
    out.append("void ComputedStyleBase::inheritFrom(const ComputedStyleBase& p) {\n%s}\n" % "".join(
        "  %s_ = p.%s_;\n" % (g["group"], g["group"]) for g in inh))
    out.append("void ComputedStyleBase::copyNonInheritedFrom(const ComputedStyleBase& o) {\n%s}\n" % "".join(
        "  %s_ = o.%s_;\n" % (g["group"], g["group"]) for g in non))
    for fn, gs, op in (("inheritedEqual", inh, "=="), ("nonInheritedEqual", non, "==")):
        body = " && ".join("%s_ == o.%s_" % (g["group"], g["group"]) for g in gs) or "true"
        out.append("bool ComputedStyleBase::%s(const ComputedStyleBase& o) const { return %s; }\n" % (fn, body))
    body = " && ".join("%s_.sameAs(o.%s_)" % (g["group"], g["group"]) for g in inh) or "true"
    out.append("bool ComputedStyleBase::inheritedDataShared(const ComputedStyleBase& o) const { return %s; }\n\n" % body)
    out.append("StyleDifference diffFields(const ComputedStyleBase& a, const ComputedStyleBase& b) {\n  StyleDifference d;\n")
    for g in model.groups:
        n = g["group"]
        fields = [f for f in model.storage_fields(g) if f["diff"] != "none" and f.get("equality") is not False]
        if not fields:
            continue
        out.append("  if (!a.%s_.sameAs(b.%s_)) {\n    const auto& x = *a.%s_;\n    const auto& y = *b.%s_;\n" % (n, n, n, n))
        for f in fields:
            sets = " ".join("d.%s = true;" % k for k in DIFFS[f["diff"]])
            out.append("    if (!(x.%s == y.%s)) { %s }\n" % (f["name"], f["name"], sets))
        out.append("  }\n")
    out.append("  return d;\n}\n\n")
    out.append(emit_property_equal(model))
    out.append("}  // namespace web::style\n")
    return "".join(out)


def unset_call(model, pid):
    return "applyUnset%s(s)" % pid


def emit_builder(model):
    out = [genlib.header(SCRIPT, "src/style/fields/*.json")]
    out.append("// Included by style/builder/style_builder.cpp inside namespace web::style::builder.\n"
               "// CSS Cascade 5 §7.3: `inherit` takes the parent's computed value (initial without a parent); `unset` is\n"
               "// inherit for inherited properties and initial otherwise. An invalid value applies unset (CSS\n"
               "// Variables 1 §3.1 invalid at computed-value time).\n\n")
    entries = []
    for pid, (g, f) in sorted(model.by_property.items()):
        conv = f["converter"]
        setter = "s.style().set%s" % pascal(f["name"])
        inherited = model.meta[pid]["inherited"]
        if not (conv == "custom" and f.get("customInherit")):
            out.append("static void applyInitial%s(StyleResolverState& s) { %s(%s); }\n" % (pid, setter, f["initial"]))
            mark = "" if inherited else "s.markExplicitInheritance(); "
            out.append("static void applyInherit%s(StyleResolverState& s) {\n"
                       "  if (!s.parentStyle()) return applyInitial%s(s);\n"
                       "  %s%s(s.parentStyle()->%s());\n}\n" % (pid, pid, mark, setter, f["name"]))
        if inherited:
            out.append("[[maybe_unused]] static void applyUnset%s(StyleResolverState& s) {\n"
                       "  if (s.parentStyle()) applyInherit%s(s); else applyInitial%s(s);\n}\n" % (pid, pid, pid))
        else:
            out.append("[[maybe_unused]] static void applyUnset%s(StyleResolverState& s) { applyInitial%s(s); }\n" % (pid, pid))
        if conv == "custom":
            pass
        elif conv == "keyword":
            out.append("static void applyValue%s(StyleResolverState& s, const css::CSSValue& v) {\n"
                       "  if (auto e = enumFromKeyword<%s>(keywordOf(v))) %s(*e); else %s;\n}\n" % (
                           pid, f["ctype"], setter, unset_call(model, pid)))
        else:
            fn = CONVERTERS[conv][0]
            val = "%s(s, v)" % fn
            if f.get("range"):
                lo, hi = f["range"]
                val = "clampTo(%s, %s, %s)" % (val, lo, hi)
            out.append("static void applyValue%s(StyleResolverState& s, const css::CSSValue& v) {\n"
                       "  auto x = %s;\n  if (s.takeComputedValueInvalid()) { %s; return; }\n  %s(std::move(x));\n}\n" % (
                           pid, val, unset_call(model, pid), setter))
        entries.append("    case css::PropertyId::%s: { static const GeneratedApplier a{&applyInitial%s, &applyInherit%s, &applyValue%s}; return &a; }\n" % (
            pid, pid, pid, pid))
    out.append("\nconst GeneratedApplier* generatedApplier(css::PropertyId id) {\n  switch (id) {\n")
    out.extend(entries)
    out.append("    default: return nullptr;\n  }\n}\n")
    return "".join(out)


def emit_property_equal(model):
    """The field comparison of one property (null-safe for virtual fields, which have no storage)."""
    out = ["bool propertyFieldsEqual(css::PropertyId id, const ComputedStyleBase& a, const ComputedStyleBase& b,\n"
           "                         bool& hasField) {\n  hasField = true;\n  switch (id) {\n"]
    for pid, (g, f) in sorted(model.by_property.items()):
        if f.get("virtual"):
            continue
        out.append("    case css::PropertyId::%s: return a.%s() == b.%s();\n" % (pid, f["name"], f["name"]))
    out.append("    default: hasField = false; return true;\n  }\n}\n\n")
    return "".join(out)


def emit_enumeration(model, source_dir):
    """CSSOM §9 / Chrome 156: getComputedStyle lists the longhands Chrome computes (chrome_properties.json
    `computed`), unprefixed names alphabetically, then -webkit- names alphabetically. Without the probe file the
    enabled, non-internal longhands of the registry stand in."""
    path = os.path.join(source_dir, "src", "css", "properties", "chrome_properties.json")
    names = []
    initials = {}
    if os.path.exists(path):
        data = genlib.read_json(path)
        for p in data.get("properties", []):
            if p.get("computed") and not p["name"].startswith("--"):
                names.append(p["name"])
                initials[p["name"]] = p.get("initial", "")
    else:
        for name, pid in model.ids.items():
            m = model.meta.get(pid)
            if m and m["enabled"] and not m["shorthand"] and not name.startswith("-internal-"):
                names.append(name)
    unprefixed = sorted(n for n in names if not n.startswith("-"))
    prefixed = sorted(n for n in names if n.startswith("-"))
    out = [genlib.header(SCRIPT, "src/css/properties/chrome_properties.json")]
    out.append("// Included by style/computed/computed_style_declaration.cpp.\n")
    out.append("static const char* const kComputedEnumeration[] = {\n")
    for n in unprefixed + prefixed:
        out.append("    \"%s\",\n" % n)
    out.append("};\nstatic constexpr size_t kComputedEnumerationCount = %d;\n" % len(unprefixed + prefixed))
    # Chrome's computed initial values (an element with `all: initial`), the fallback for properties whose registry
    # initial value is not a parsable value.
    out.append("static const char* const kChromeInitialValues[] = {\n")
    for n in unprefixed + prefixed:
        out.append("    %s,\n" % genlib.c_string(initials.get(n, "")))
    out.append("};\n")
    return "".join(out)


def emit_computed(model):
    out = [genlib.header(SCRIPT, "src/style/fields/*.json")]
    out.append("// Included by style/computed/computed_value.cpp inside namespace web::style.\n"
               "// Returns null for properties without a field (generic storage).\n\n"
               "static RefPtr<const css::CSSValue> generatedComputedValue(css::PropertyId id, const ComputedStyle& style,\n"
               "                                                          const ComputedValueContext& ctx) {\n"
               "  (void)ctx;\n  switch (id) {\n")
    for pid, (g, f) in sorted(model.by_property.items()):
        if f["computed"] == "custom":
            expr = "computedValue%s(style, ctx)" % pid
        else:
            expr = CONVERTERS[f["converter"]][1].format(g=f["name"])
        out.append("    case css::PropertyId::%s: return %s;\n" % (pid, expr))
    out.append("    default: return nullptr;\n  }\n}\n")
    return "".join(out)


def main():
    args = genlib.parse_args(__doc__.splitlines()[0])
    css_dir = os.path.join(args.out_dir, "css")
    registry = read_registry(css_dir)
    groups, inputs = load_groups(args.source_dir)
    model = Model(groups, registry)
    outs = {
        "style/computed_style_base.h": emit_header(model, inputs),
        "style/computed_style_base.cpp": emit_cpp(model),
        "style/style_builder_generated.inc": emit_builder(model),
        "style/computed_value_generated.inc": emit_computed(model),
        "style/computed_enumeration.inc": emit_enumeration(model, args.source_dir),
    }
    for rel, content in outs.items():
        genlib.write_if_changed(os.path.join(args.out_dir, rel), content)


if __name__ == "__main__":
    main()
