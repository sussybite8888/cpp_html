"""Merged WebIDL model: partials, mixins, includes, typedefs, inheritance and exposure.

WebIDL section 2.2 (interfaces, partial interfaces), 2.3 (interface mixins and includes statements),
2.4 (callback interfaces), 2.5 (namespaces), 2.7 (dictionaries), 2.8 (enumerations), 2.10 (typedefs),
3.3.7 ([Exposed]: exposure sets), 3.3.13 ([Global]: global names).
"""

import glob
import os

from . import parser
from .ast import ExtAttrs, Type


class Origin:
    """Where a member was declared: the IDL file, the definition that declares it (`fragment`: the
    interface, namespace or mixin name), whether that definition was a partial, and its extended
    attributes (a partial's [Exposed] / [SecureContext] apply to its members)."""
    __slots__ = ("file", "fragment", "partial", "mixin", "def_ext_attrs")

    def __init__(self, file, fragment, partial, mixin, def_ext_attrs):
        self.file = file
        self.fragment = fragment
        self.partial = partial
        self.mixin = mixin  # the mixin name for members that come from an includes statement
        self.def_ext_attrs = def_ext_attrs


class Interface:
    """An interface, callback interface, namespace or mixin after merging (kind from ast.Definition)."""

    def __init__(self, name, kind):
        self.name = name
        self.kind = kind
        self.inherits = None
        self.ext_attrs = ExtAttrs()
        self.members = []       # own members (incl. partials), each with .origin
        self.mixins = []        # included mixin names (interfaces only), in includes-statement order
        self.files = set()
        self.defined = False    # a non-partial definition exists
        self.def_file = None
        self.parent = None      # resolved Interface
        self.all_members = []   # members + included mixin members (set by Model.finish)

    def __repr__(self):
        return "Interface(%s %s)" % (self.kind, self.name)

    def ancestors(self):
        """This interface and its inherited interfaces, most derived first."""
        out, seen, cur = [], set(), self
        while cur is not None and cur.name not in seen:
            seen.add(cur.name)
            out.append(cur)
            cur = cur.parent
        return out


class Dictionary:
    def __init__(self, name):
        self.name = name
        self.inherits = None
        self.parent = None
        self.members = []
        self.files = set()
        self.defined = False
        self.ext_attrs = ExtAttrs()

    def chain(self):
        """Base dictionary first (WebIDL section 3.2.17 step 3: the inheritance order)."""
        out, seen, cur = [], set(), self
        while cur is not None and cur.name not in seen:
            seen.add(cur.name)
            out.append(cur)
            cur = cur.parent
        return list(reversed(out))


# Interface aliases (WebIDL [LegacyWindowAlias]) that IDL files use as type names (svg-dom change request).
LEGACY_WINDOW_ALIAS_TYPES = {"SVGPoint": "DOMPoint", "SVGRect": "DOMRect", "SVGMatrix": "DOMMatrix"}


class ModelError(Exception):
    pass


TRUSTED_TYPES = frozenset(("TrustedHTML", "TrustedScript", "TrustedScriptURL"))  # not exposed (ARCHITECTURE.md section 19)
GLOBAL_BITS = {"Window": 1, "DedicatedWorker": 2}  # js::ExposureBits (docs/design/js.md section 4)


class Model:
    def __init__(self):
        self.interfaces = {}    # interfaces, callback interfaces and namespaces
        self.mixins = {}
        self.dictionaries = {}
        self.enums = {}         # name -> Definition
        self.typedefs = {}
        self.callbacks = {}     # callback functions
        self.includes = []      # (interface, mixin, file)
        self.files = {}         # basename -> [Definition]
        self.errors = []        # semantic problems found while merging (reported by --check)
        self.hidden = None      # callable(name) -> True for an interface no manifest implements (union alternatives drop)
        self.global_names = {}  # global name -> interface name ([Global], section 3.3.13)

    # --- loading -----------------------------------------------------------------------------------------

    def add_file(self, path, text=None):
        base = os.path.basename(path)
        if text is None:
            with open(path, "r", encoding="utf-8") as f:
                text = f.read()
        defs = parser.parse(text, base)
        self.files[base] = defs
        for d in defs:
            self._add(d)

    def _add(self, d):
        if d.kind in ("interface", "callback interface", "namespace", "mixin"):
            table = self.mixins if d.kind == "mixin" else self.interfaces
            it = table.get(d.name)
            if it is None:
                it = table[d.name] = Interface(d.name, d.kind)
            elif it.kind != d.kind:
                self.errors.append("%s:%d: %s %s redeclared as a %s" % (d.file, d.line, it.kind, d.name, d.kind))
                return
            it.files.add(d.file)
            if not d.partial:
                if it.defined:
                    self.errors.append("%s:%d: %s %s is defined twice (also in %s)"
                                       % (d.file, d.line, d.kind, d.name, it.def_file))
                it.defined = True
                it.def_file = d.file
                it.inherits = d.inherits
                it.ext_attrs = ExtAttrs(list(d.ext_attrs) + list(it.ext_attrs))
            for m in d.members:
                m.origin = Origin(d.file, d.name, d.partial, d.name if d.kind == "mixin" else None, d.ext_attrs)
                it.members.append(m)
        elif d.kind == "dictionary":
            dd = self.dictionaries.get(d.name)
            if dd is None:
                dd = self.dictionaries[d.name] = Dictionary(d.name)
            dd.files.add(d.file)
            if not d.partial:
                if dd.defined:
                    self.errors.append("%s:%d: dictionary %s is defined twice" % (d.file, d.line, d.name))
                dd.defined = True
                dd.inherits = d.inherits
                dd.ext_attrs = d.ext_attrs
            for m in d.members:
                m.origin = Origin(d.file, d.name, d.partial, None, d.ext_attrs)
                dd.members.append(m)
        elif d.kind in ("enum", "typedef", "callback"):
            table = {"enum": self.enums, "typedef": self.typedefs, "callback": self.callbacks}[d.kind]
            if d.name in table:
                self.errors.append("%s:%d: %s %s is defined twice (also in %s)"
                                   % (d.file, d.line, d.kind, d.name, table[d.name].file))
            else:
                table[d.name] = d
        elif d.kind == "includes":
            self.includes.append((d.name, d.mixin, d.file))

    def finish(self):
        """Resolves inheritance and includes statements; records semantic errors."""
        for it in self.interfaces.values():
            if not it.defined:
                self.errors.append("%s: partial %s %s has no definition" % (sorted(it.files)[0], it.kind, it.name))
            if it.inherits:
                it.parent = self.interfaces.get(it.inherits)
                if it.parent is None:
                    self.errors.append("%s: %s inherits from unknown interface %s"
                                       % (it.def_file, it.name, it.inherits))
            g = it.ext_attrs.get("Global")
            if g is not None:
                for n in (g.values() or [it.name]):
                    self.global_names[n] = it.name
        for it in self.interfaces.values():  # inheritance cycles (section 2.2: acyclic)
            seen, cur = set(), it
            while cur is not None:
                if cur.name in seen:
                    self.errors.append("%s: inheritance cycle through %s" % (it.def_file, it.name))
                    it.parent = None
                    break
                seen.add(cur.name)
                cur = cur.parent
        for m in self.mixins.values():
            if not m.defined:
                self.errors.append("%s: partial mixin %s has no definition" % (sorted(m.files)[0], m.name))
        for name, mixin, file in self.includes:
            it = self.interfaces.get(name)
            if it is None or self.mixins.get(mixin) is None:
                self.errors.append("%s: includes statement %s includes %s names an unknown definition"
                                   % (file, name, mixin))
                continue
            if mixin not in it.mixins:
                it.mixins.append(mixin)
        for d in self.dictionaries.values():
            if not d.defined:
                self.errors.append("%s: partial dictionary %s has no definition" % (sorted(d.files)[0], d.name))
            if d.inherits:
                d.parent = self.dictionaries.get(d.inherits)
                if d.parent is None:
                    self.errors.append("dictionary %s inherits from unknown dictionary %s" % (d.name, d.inherits))
        for it in self.interfaces.values():
            # Section 2.3: an interface's members include the members of every mixin it includes, in the
            # order of the includes statements; a mixin member's origin keeps the mixin's file.
            it.all_members = list(it.members)
            for mixin in it.mixins:
                for m in self.mixins[mixin].members:
                    it.all_members.append(m)

    # --- queries -----------------------------------------------------------------------------------------

    def kind_of(self, name):
        """The definition kind a type identifier names, after typedef resolution."""
        if name in self.interfaces:
            return self.interfaces[name].kind
        if name in self.dictionaries:
            return "dictionary"
        if name in self.enums:
            return "enum"
        if name in self.callbacks:
            return "callback"
        if name in self.typedefs:
            return "typedef"
        if name == "WindowProxy":  # HTML section 7.2.3: the WindowProxy type is the Window interface
            return "interface"
        return None

    def resolve(self, t, depth=0):
        """Expands typedefs in `t` (section 2.10); the result keeps nullability and extended attributes."""
        if depth > 32:
            raise ModelError("typedef cycle at %s" % t)
        if t.union is not None:
            out = t.copy()
            out.union = [self.resolve(u, depth + 1) for u in t.union]
            # ARCHITECTURE.md section 19: Trusted Types are not exposed, so the Trusted* members of a union
            # drop out ((TrustedHTML or DOMString) is a DOMString) and a single remaining member is the type.
            # An interface no manifest implements (SVGScriptElement in HTMLOrSVGScriptElement) has no instances either,
            # so its alternative drops out the same way (`hidden` is set by the generator once manifests are loaded).
            kept = [u for u in out.union if u.union is not None or u.generic or
                    (u.name not in TRUSTED_TYPES and not (self.hidden and self.hidden(u.name)))]
            if len(kept) != len(out.union) and kept:
                if len(kept) == 1:
                    only = kept[0].copy()
                    only.nullable = only.nullable or out.nullable
                    only.ext_attrs = ExtAttrs(list(out.ext_attrs) + list(only.ext_attrs))
                    return only
                out.union = kept
            return out
        if t.generic:
            out = t.copy()
            out.args = [self.resolve(a, depth + 1) for a in t.args]
            return out
        if t.name == "WindowProxy":
            out = t.copy()
            out.name = "Window"
            return out
        if t.name == "CSSOMString" and t.name not in self.typedefs:
            # CSSOM section 3: CSSOMString is DOMString or USVString at the implementation's choice, and webref
            # declares no typedef for it; Blink (and so Chrome) uses DOMString.
            out = t.copy()
            out.name = "DOMString"
            return out
        if t.name in LEGACY_WINDOW_ALIAS_TYPES and t.name not in self.interfaces and t.name not in self.typedefs:
            # Geometry Interfaces 1: DOMPoint, DOMRect and DOMMatrix carry [LegacyWindowAlias=SVGPoint / SVGRect /
            # SVGMatrix], and SVG.idl names its types by those aliases (SVGRect getBBox(), SVGPoint currentTranslate).
            out = t.copy()
            out.name = LEGACY_WINDOW_ALIAS_TYPES[t.name]
            return out
        td = self.typedefs.get(t.name)
        if td is None:
            return t
        inner = self.resolve(td.type, depth + 1).copy()
        inner.nullable = inner.nullable or t.nullable
        inner.ext_attrs = ExtAttrs(list(t.ext_attrs) + list(inner.ext_attrs))
        return inner

    def flattened_union(self, t):
        """Section 2.13.32 "flattened member types" plus whether any member is nullable / a dictionary
        ("number of nullable member types")."""
        out, nullable = [], False

        def walk(u):
            nonlocal nullable
            u = self.resolve(u)
            if u.nullable:
                nullable = True
            if u.union is not None:
                for v in u.union:
                    walk(v)
            else:
                v = u.copy()
                v.nullable = False
                out.append(v)

        for u in t.union:
            walk(u)
        return out, nullable

    def exposure_bits(self, names):
        bits = 0
        for n in names:
            if n == "*":
                return GLOBAL_BITS["Window"] | GLOBAL_BITS["DedicatedWorker"]
            if n == "Window":
                bits |= GLOBAL_BITS["Window"]
            elif n in ("Worker", "DedicatedWorker"):
                bits |= GLOBAL_BITS["DedicatedWorker"]
        return bits

    def interface_exposure(self, it):
        ex = it.ext_attrs.get("Exposed")
        if ex is None:
            # Section 3.3.7: an interface without [Exposed] is an error, except legacy callback interfaces
            # with constants; default to Window so such definitions still bind.
            return GLOBAL_BITS["Window"]
        return self.exposure_bits(ex.values())

    def member_exposure(self, it, m):
        """Section 3.3.7 "exposure set": the member's own [Exposed], else its (partial) definition's, else the
        host interface's; always intersected with the host interface's."""
        host = self.interface_exposure(it)
        ex = m.ext_attrs.get("Exposed")
        if ex is None and m.origin is not None:
            ex = m.origin.def_ext_attrs.get("Exposed")
        if ex is None:
            return host
        return self.exposure_bits(ex.values()) & host

    def member_secure_context(self, it, m):
        """Section 3.3.17 [SecureContext] on the member, its partial/mixin definition or the interface."""
        if m.ext_attrs.has("SecureContext") or it.ext_attrs.has("SecureContext"):
            return True
        return m.origin is not None and m.origin.def_ext_attrs.has("SecureContext")

    def member_cross_origin_isolated(self, it, m):
        if m.ext_attrs.has("CrossOriginIsolated") or it.ext_attrs.has("CrossOriginIsolated"):
            return True
        return m.origin is not None and m.origin.def_ext_attrs.has("CrossOriginIsolated")


def load(idl_dir, files=None):
    """Parses every *.idl of `idl_dir` (or the given paths) into a finished Model. Raises
    parser.IDLError on a syntax error."""
    model = Model()
    paths = files if files is not None else sorted(glob.glob(os.path.join(idl_dir, "*.idl")))
    for p in paths:
        model.add_file(p)
    model.finish()
    return model


def is_type(t, *names):
    return t.union is None and not t.generic and t.name in names


def plain(name):
    return Type(name)
