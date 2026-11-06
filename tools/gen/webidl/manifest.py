"""Binding manifests: loading, validation and member claims (docs/design/js.md section 6).

A manifest is one JSON object per src/<module>/manifests/*.json file:

  "interfaces": {Name: {...}}   the interface (or namespace) this module implements; exactly one owner.
      idl            IDL files whose members of Name are bound (its own definition, partials and the
                     mixins Name includes that are declared in those files, unless a "partials" entry of
                     some manifest claims that mixin)
      header, class  the C++ header and class (not needed with "custom": true)
      members        per-member overrides: get / set / impl (method name, or a qualified free function),
                     throws, custom (hand-written in src/bindings/custom/<module>/), unimplemented,
                     bufferMode ("copy" | "inPlace" | "transfer"), reflect (html content attribute name),
                     hidden (the member is not exposed: webref's IDL has it, Chrome does not)
      unimplemented  member names bound as throwing NotSupportedError
      custom         true: the whole interface is hand-written (custom code defines k<Name>WrapperTypeInfo)
      constructorContext  "context" (dom::ExecutionContext&, default) or "realm" (js::Realm&)
      bufferMode     default buffer mode of the interface's members
      active         the class has pending activity (WrapperTypeInfo::isActive)
      legacyCaller   an operation name: the wrappers are callable and [[Call]] runs that operation with the
                     wrapper as this (HTMLAllCollection: "item", HTML section 2.6.2.1)
      htmlDDA        the wrappers get the [[IsHTMLDDA]] slot (JS_SetIsHTMLDDA; typeof is "undefined")
      serializable   {"serialize": fn, "deserialize": fn, "transfer": fn} for [Serializable]/[Transferable]
  "partials": {Name: {...}}     members of an interface partial or of a mixin implemented by this module:
      idl, header, members (as above); interface (a mixin claim restricted to the members the named includer gets:
      Document's GlobalEventHandlers); overrides (per-member overrides that do not restrict the claim to those
      members, unlike "members"); class (members are methods of that class, the bound object being
      cast to it; default: the interface's own class) or freeFunctions (a namespace: members are free functions taking the object first, or
      dom::ExecutionContext& first for mixins of [Global] interfaces). When "members" is given the claim is
      exactly those members, so several modules can share one (interface, file) fragment; without it the
      claim is the whole fragment.
  "dictionaries": {Name: {header, struct, fields: {idlName: cppField | {field, specified}}}}
  "enums": {Name: {header, enum, values: {"idl-value": "Enumerator"}}}
  "callbacks": {Name: {header, class, method}}   callback functions and callback interfaces
  "globals": {Name: {header, class}}             the C++ class of a [Global] interface
  "strict": bool  members whose C++ is missing are compile errors (true) or are left unexposed (false).
                  Default true, except the wave-0 seed manifests of LENIENT_SEEDS. Only those seeds and the
                  generator's test manifests (outside src/) may set false; anywhere else it is an error.

Errors (ManifestError) are generation failures: unknown or doubly claimed definitions and fragments,
claimed IDL files that do not declare the definition, and member names that the claimed fragments do
not contain ("missing members are errors").
"""

import glob
import json
import os

# Manifests written in wave 0, before the generator existed, that claim members whose C++ has not been
# written yet (their owners extend them: browser-core, js-script-execution, js-runtime-gc). Their missing
# members stay unexposed instead of failing the build; a manifest's own "strict" key overrides this.
LENIENT_SEEDS = {
    "src/browser/manifests/window.json",
    "src/js/manifests/js_script.json",
    "src/js/manifests/js_core.json",
}

_TOP_KEYS = {"interfaces", "partials", "dictionaries", "enums", "callbacks", "globals", "strict"}
_CLAIM_KEYS = {"idl", "header", "class", "members", "unimplemented", "custom", "constructorContext", "bufferMode",
               "active", "serializable", "freeFunctions", "strict", "legacyCaller", "htmlDDA", "interface",
               "overrides"}
_MEMBER_KEYS = {"get", "set", "impl", "throws", "custom", "unimplemented", "bufferMode", "reflect", "static", "hidden"}
BUFFER_MODES = {"copy", "inPlace", "transfer"}


class ManifestError(Exception):
    pass


class Claim:
    """One "interfaces" or "partials" entry."""

    def __init__(self, kind, target, info, file, module, strict):
        self.kind = kind              # "interface" | "partial"
        self.target = target          # interface, namespace or mixin name
        self.file = file              # repo-relative manifest path
        self.module = module
        self.strict = bool(info.get("strict", strict))
        self.idl = list(info.get("idl", []))
        self.header = info.get("header")
        self.cls = info.get("class")
        self.free_ns = info.get("freeFunctions")
        self.members = dict(info.get("members", {}))
        self.subset = set(self.members) if (kind == "partial" and self.members) else None
        self.members.update(info.get("overrides", {}))
        self.includer = info.get("interface")  # a mixin claim only for this includer (None: every includer)
        self.unimplemented = set(info.get("unimplemented", []))
        self.custom = bool(info.get("custom", False))
        self.constructor_context = info.get("constructorContext", "context")
        self.buffer_mode = info.get("bufferMode", "copy")
        self.active = bool(info.get("active", False))
        self.serializable = info.get("serializable")
        self.legacy_caller = info.get("legacyCaller")  # operation the platform object's [[Call]] forwards to
        self.html_dda = bool(info.get("htmlDDA", False))  # [[IsHTMLDDA]] (HTML section 2.6.2.1, ECMA-262 B.3.6)

    def override(self, name):
        return self.members.get(name, {}) if name else {}

    def __repr__(self):
        return "Claim(%s %s in %s)" % (self.kind, self.target, self.file)


class Mapping:
    def __init__(self, name, info, file, module):
        self.name = name
        self.info = info
        self.file = file
        self.module = module
        self.header = info.get("header")


class Manifests:
    def __init__(self):
        self.interfaces = {}   # name -> Claim (kind "interface")
        self.partials = []     # Claims (kind "partial")
        self.dictionaries = {}  # name -> Mapping
        self.enums = {}
        self.callbacks = {}
        self.globals = {}
        self.files = []

    def all_claims(self):
        return list(self.interfaces.values()) + self.partials


def _fail(file, message):
    raise ManifestError("%s: %s" % (file, message))


def load(paths, source_dir):
    """Loads and structurally validates manifests (semantic checks against the IDL: validate())."""
    out = Manifests()
    for path in sorted(paths):
        rel = os.path.relpath(path, source_dir).replace(os.sep, "/")
        parts = rel.split("/")
        # src/<module>/manifests/<file>.json belongs to <module>; any other manifest (the generator test set)
        # is its own module named after the file.
        module = parts[1] if len(parts) > 3 and parts[0] == "src" else os.path.splitext(parts[-1])[0]
        try:
            with open(path, "r", encoding="utf-8") as f:
                data = json.load(f)
        except (OSError, ValueError, UnicodeDecodeError) as e:
            _fail(rel, "cannot read manifest: %s" % e)
        if not isinstance(data, dict):
            _fail(rel, "a manifest is one JSON object")
        unknown = set(data) - _TOP_KEYS
        if unknown:
            _fail(rel, "unknown top-level keys %s" % sorted(unknown))
        if "strict" in data and not isinstance(data["strict"], bool):
            _fail(rel, "strict must be true or false")
        _check_lenient(rel, data)
        strict = data.get("strict", rel not in LENIENT_SEEDS)
        out.files.append(rel)
        for section in ("interfaces", "partials"):
            entries = data.get(section, {})
            if not isinstance(entries, dict):
                _fail(rel, "%s must be an object" % section)
            for name, info in entries.items():
                _check_claim(rel, section, name, info)
                claim = Claim("interface" if section == "interfaces" else "partial", name, info, rel, module, strict)
                if section == "interfaces":
                    if name in out.interfaces:
                        _fail(rel, "interface %s is already claimed by %s" % (name, out.interfaces[name].file))
                    out.interfaces[name] = claim
                else:
                    out.partials.append(claim)
        for section, table in (("dictionaries", out.dictionaries), ("enums", out.enums),
                               ("callbacks", out.callbacks), ("globals", out.globals)):
            entries = data.get(section, {})
            if not isinstance(entries, dict):
                _fail(rel, "%s must be an object" % section)
            for name, info in entries.items():
                if not isinstance(info, dict) or not isinstance(info.get("header"), str):
                    _fail(rel, "%s.%s needs a \"header\"" % (section, name))
                need = {"dictionaries": "struct", "enums": "enum", "callbacks": "class", "globals": "class"}[section]
                if not isinstance(info.get(need), str):
                    _fail(rel, "%s.%s needs \"%s\"" % (section, name, need))
                _check_mapping(rel, section, name, info)
                if name in table:
                    _fail(rel, "%s %s is already mapped by %s" % (section[:-1], name, table[name].file))
                table[name] = Mapping(name, info, rel, module)
    return out


def _check_lenient(rel, data):
    """js.md section 6: a claimed member whose C++ is missing is a compile error. Only the wave-0 seeds
    (LENIENT_SEEDS) and the generator's own test manifests, outside src/, may opt out with "strict": false."""
    if rel in LENIENT_SEEDS or not rel.startswith("src/"):
        return
    where = ["strict"] if data.get("strict") is False else []
    for section in ("interfaces", "partials", "dictionaries", "enums", "callbacks", "globals"):
        entries = data.get(section)
        if isinstance(entries, dict):
            where += ["%s.%s.strict" % (section, n) for n, info in entries.items()
                      if isinstance(info, dict) and info.get("strict") is False]
    if where:
        _fail(rel, "%s: \"strict\": false is reserved for the wave-0 seed manifests (js.md section 6: missing C++ "
              "is a compile error; list members the module does not implement under \"unimplemented\")"
              % ", ".join(where))


def _check_mapping(rel, section, name, info):
    """Value types of a "dictionaries" / "enums" / "callbacks" / "globals" entry."""
    for key, value in info.items():
        where = "%s.%s.%s" % (section, name, key)
        if key in ("header", "struct", "enum", "class", "method"):
            if not isinstance(value, str):
                _fail(rel, "%s must be a string" % where)
        elif key == "strict":
            if not isinstance(value, bool):
                _fail(rel, "%s must be true or false" % where)
        elif key == "values" and section == "enums":
            if not isinstance(value, dict) or not all(isinstance(k, str) and isinstance(v, str) and v.isidentifier()
                                                      for k, v in value.items()):
                _fail(rel, "%s must map IDL values to C++ enumerator names" % where)
        elif key == "fields" and section == "dictionaries":
            if not isinstance(value, dict):
                _fail(rel, "%s must be an object" % where)
            for f, spec in value.items():
                ok = isinstance(spec, str) or (isinstance(spec, dict) and set(spec) <= {"field", "specified"} and
                                               all(isinstance(x, str) for x in spec.values()))
                if not ok:
                    _fail(rel, "%s.%s must be a field name or {\"field\", \"specified\"}" % (where, f))
        else:
            _fail(rel, "%s: unknown key" % where)


def _check_claim(rel, section, name, info):
    if not isinstance(info, dict):
        _fail(rel, "%s.%s must be an object" % (section, name))
    unknown = set(info) - _CLAIM_KEYS
    if unknown:
        _fail(rel, "%s.%s: unknown keys %s" % (section, name, sorted(unknown)))
    idl = info.get("idl")
    if not isinstance(idl, list) or not idl or not all(isinstance(f, str) for f in idl):
        _fail(rel, "%s.%s needs \"idl\": a non-empty list of IDL file names" % (section, name))
    if not info.get("custom") and section == "partials" and not isinstance(info.get("header"), str):
        _fail(rel, "%s.%s needs a \"header\"" % (section, name))
    members = info.get("members", {})
    if not isinstance(members, dict):
        _fail(rel, "%s.%s.members must be an object" % (section, name))
    if not isinstance(info.get("overrides", {}), dict):
        _fail(rel, "%s.%s.overrides must be an object" % (section, name))
    if "interface" in info and not (section == "partials" and isinstance(info["interface"], str)):
        _fail(rel, "%s.%s.interface must be an interface name on a partials entry" % (section, name))
    members = dict(members, **info.get("overrides", {}))
    for m, o in members.items():
        if not isinstance(o, dict) or set(o) - _MEMBER_KEYS:
            _fail(rel, "%s.%s.members.%s: an object with keys from %s" % (section, name, m, sorted(_MEMBER_KEYS)))
        for key, value in o.items():
            if key in ("get", "set", "impl") and not (isinstance(value, str) and value):
                _fail(rel, "%s.%s.members.%s.%s must be a C++ name" % (section, name, m, key))
            if key in ("throws", "custom", "unimplemented", "static", "hidden") and not isinstance(value, bool):
                _fail(rel, "%s.%s.members.%s.%s must be true or false" % (section, name, m, key))
            if key == "reflect" and not (value is True or (isinstance(value, str) and value)):
                _fail(rel, "%s.%s.members.%s.reflect must be true or a content attribute name" % (section, name, m))
        if "bufferMode" in o and not (isinstance(o["bufferMode"], str) and o["bufferMode"] in BUFFER_MODES):
            _fail(rel, "%s.%s.members.%s: bufferMode must be one of %s" % (section, name, m, sorted(BUFFER_MODES)))
    if not (isinstance(info.get("bufferMode", "copy"), str) and info.get("bufferMode", "copy") in BUFFER_MODES):
        _fail(rel, "%s.%s: bufferMode must be one of %s" % (section, name, sorted(BUFFER_MODES)))
    if info.get("constructorContext", "context") not in ("context", "realm") or \
            not isinstance(info.get("constructorContext", "context"), str):
        _fail(rel, "%s.%s: constructorContext must be \"context\" or \"realm\"" % (section, name))
    if "legacyCaller" in info and not isinstance(info["legacyCaller"], str):
        _fail(rel, "%s.%s.legacyCaller must be an operation name" % (section, name))
    for key in ("custom", "active", "htmlDDA", "strict"):
        if key in info and not isinstance(info[key], bool):
            _fail(rel, "%s.%s.%s must be true or false" % (section, name, key))
    for key in ("header", "class", "freeFunctions"):
        if key in info and not isinstance(info[key], str):
            _fail(rel, "%s.%s.%s must be a string" % (section, name, key))
    ser = info.get("serializable")
    if ser is not None and not (isinstance(ser, dict) and set(ser) <= {"serialize", "deserialize", "transfer",
                                                                      "receiveTransfer"} and
                                all(isinstance(v, str) and v for v in ser.values())):
        _fail(rel, "%s.%s.serializable must map serialize/deserialize/transfer/receiveTransfer to functions"
              % (section, name))
    un = info.get("unimplemented", [])
    if not isinstance(un, list) or not all(isinstance(u, str) for u in un):
        _fail(rel, "%s.%s.unimplemented must be a list of member names" % (section, name))


def find_manifests(source_dir, patterns=None):
    pats = patterns or [os.path.join(source_dir, "src", "*", "manifests", "*.json")]
    out = []
    for p in pats:
        out.extend(glob.glob(p if os.path.isabs(p) else os.path.join(source_dir, p)))
    return sorted(set(out))


# --- semantic validation and member assignment ------------------------------------------------------------

# Member keys that name unnamed members in "members" / "unimplemented".
SPECIAL_KEYS = {"constructor", "stringifier", "iterable", "asyncIterable", "maplike", "setlike", "indexedGetter",
                "namedGetter", "indexedSetter", "namedSetter", "namedDeleter"}


def member_key(m):
    if m.name:
        return m.name
    if m.kind == "constructor":
        return "constructor"
    if m.kind in ("iterable",):
        return "iterable"
    if m.kind == "async_iterable":
        return "asyncIterable"
    if m.kind in ("maplike", "setlike"):
        return m.kind
    if m.kind == "stringifier" or (m.kind == "operation" and m.stringifier):
        return "stringifier"
    if m.kind == "operation" and m.special:
        # WebIDL section 2.5.6: an indexed special has an `unsigned long` first argument, a named one a
        # DOMString first argument.
        first = m.args[0].type if m.args else None
        indexed = first is not None and first.union is None and first.name == "unsigned long"
        return ("indexed" if indexed else "named") + m.special[:1].upper() + m.special[1:]
    return ""


class Assignment:
    """The claim of every member of every exposed interface (Binder in emit.py consumes it)."""

    def __init__(self):
        self.claim_of = {}      # (interface name, id(member)) -> Claim
        self.unclaimed = []     # (interface, member key, file, fragment)
        self.exposed = {}       # interface name -> interface Claim


def validate(model, manifests):
    """Checks every claim against the IDL model and assigns members to claims. Raises ManifestError."""
    files = model.files
    # Mixin claims ("partials" naming a mixin) and partial-interface claims, keyed by (target, file).
    by_fragment = {}
    for c in manifests.partials:
        target_is_mixin = c.target in model.mixins
        if not target_is_mixin and c.target not in model.interfaces:
            _fail(c.file, "partials.%s names no IDL interface, namespace or mixin" % c.target)
        if c.includer is not None and not (target_is_mixin and (c.includer, c.target) in
                                           {(i, mx) for i, mx, _ in model.includes}):
            _fail(c.file, "partials.%s.interface: %s does not include the mixin %s" % (c.target, c.includer, c.target))
        for f in c.idl:
            if f not in files:
                _fail(c.file, "partials.%s: no IDL file %s" % (c.target, f))
            if not any(d.name == c.target and d.kind in ("interface", "mixin", "namespace", "callback interface")
                       for d in files[f]):
                _fail(c.file, "partials.%s: %s does not declare %s" % (c.target, f, c.target))
            prev = by_fragment.setdefault((c.target, f), [])
            for p in prev:
                if p.includer != c.includer and p.includer is not None and c.includer is not None:
                    continue  # different includers never see each other's claims
                if p.subset is None or c.subset is None or (p.subset & c.subset):
                    _fail(c.file, "fragment (%s, %s) is already claimed by %s" % (c.target, f, p.file))
            prev.append(c)
    for name, c in manifests.interfaces.items():
        it = model.interfaces.get(name)
        if it is None:
            _fail(c.file, "interfaces.%s names no IDL interface or namespace%s"
                  % (name, " (it is a mixin: claim it under \"partials\")" if name in model.mixins else ""))
        if it.kind == "callback interface" and not any(m.kind == "const" for m in it.members):
            _fail(c.file, "interfaces.%s: a callback interface without constants has no interface object" % name)
        if not c.custom and not c.header and it.kind in ("interface", "namespace"):
            _fail(c.file, "interfaces.%s needs a \"header\"" % name)
        if not c.custom and not c.cls and it.kind == "interface":
            _fail(c.file, "interfaces.%s needs a \"class\"" % name)
        if not c.custom and not c.cls and not c.free_ns and it.kind == "namespace":
            _fail(c.file, "interfaces.%s (a namespace) needs \"class\" or \"freeFunctions\"" % name)
        for f in c.idl:
            if f not in files:
                _fail(c.file, "interfaces.%s: no IDL file %s" % (name, f))
            declares = any(d.name == name for d in files[f])
            mixin_here = any(d.kind == "mixin" and d.name in it.mixins for d in files[f])
            if not declares and not mixin_here:
                _fail(c.file, "interfaces.%s: %s declares neither %s nor a mixin it includes" % (name, f, name))
            for p in by_fragment.get((name, f), []):
                if p.subset is None and p.includer in (None, name):
                    _fail(p.file, "fragment (%s, %s) is already claimed by %s" % (name, f, c.file))
    for table, kind, defs in ((manifests.dictionaries, "dictionary", model.dictionaries),
                              (manifests.enums, "enum", model.enums), (manifests.callbacks, "callback", None),
                              (manifests.globals, "global", model.interfaces)):
        for name, mp in table.items():
            if kind == "callback":
                ok = name in model.callbacks or (name in model.interfaces and
                                                 model.interfaces[name].kind == "callback interface")
            else:
                ok = name in defs
            if not ok:
                _fail(mp.file, "%s %s is not defined in the IDL" % (kind, name))
            if kind == "global" and not model.interfaces[name].ext_attrs.has("Global"):
                _fail(mp.file, "globals.%s: the interface has no [Global] extended attribute" % name)
    for name, mp in manifests.enums.items():
        values = mp.info.get("values", {})
        bad = set(values) - set(model.enums[name].values)
        if bad:
            _fail(mp.file, "enums.%s.values: %s are not values of the IDL enum" % (name, sorted(bad)))
    for name, mp in manifests.dictionaries.items():
        known = set()
        for d in model.dictionaries[name].chain():
            if d.name == name:
                known |= {m.name for m in d.members}
        bad = set(mp.info.get("fields", {})) - known
        if bad:
            _fail(mp.file, "dictionaries.%s.fields: %s are not members of the dictionary" % (name, sorted(bad)))

    result = Assignment()
    seen_partial_members = {}  # (claim id) -> set of member keys found
    for name, c in manifests.interfaces.items():
        it = model.interfaces[name]
        result.exposed[name] = c
        mixins_claimed = {p.target for p in manifests.partials
                          if p.target in model.mixins and p.includer in (None, name)}
        found = set()
        for m in it.all_members if it.kind != "namespace" else it.members:
            o = m.origin
            key = member_key(m)
            target = o.mixin if o.mixin else name
            claim = None
            for p in by_fragment.get((target, o.file), []):
                if p.includer not in (None, name):
                    continue
                if p.subset is None or key in p.subset:
                    claim = p
                    break
            if claim is None and o.file in c.idl and not (o.mixin and o.mixin in mixins_claimed):
                claim = c
            if claim is None:
                result.unclaimed.append((name, key, o.file, target))
                continue
            result.claim_of[(name, id(m))] = claim
            if claim is c:
                found.add(key)
            else:
                seen_partial_members.setdefault(id(claim), set()).add(key)
        if c.legacy_caller and not any(m.kind == "operation" and m.name == c.legacy_caller and not m.static
                                       for m in it.all_members):
            _fail(c.file, "interfaces.%s.legacyCaller: %s is not a regular operation of the interface"
                  % (name, c.legacy_caller))
        for key in list(c.members) + list(c.unimplemented):
            if key not in found and key not in _factory_names(it):
                _fail(c.file, "interfaces.%s: member %s is not in the claimed IDL fragments %s" % (name, key, c.idl))
    for p in manifests.partials:
        if p.target in model.mixins:
            m = model.mixins[p.target]
            present = {member_key(x) for x in m.members if x.origin.file in p.idl}
        else:
            it = model.interfaces[p.target]
            present = {member_key(x) for x in it.members if x.origin.file in p.idl}
        for key in list(p.members) + list(p.unimplemented):
            if key not in present:
                _fail(p.file, "partials.%s: member %s is not in the claimed IDL fragments %s" % (p.target, key, p.idl))
    return result


def _factory_names(it):
    out = set()
    for a in it.ext_attrs:
        if a.name == "LegacyFactoryFunction" and isinstance(a.value, str):
            out.add(a.value)
    return out
