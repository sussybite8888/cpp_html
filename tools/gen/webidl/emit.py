"""C++ emission: per-interface binding files, per-module conversions, the registry (docs/design/js.md sections
4-6). Every generated algorithm cites the WebIDL section it implements in the generated comments of this file.

Member calls bind by C++ requires-expressions over the call forms of js.md section 6 (`self.op(args..., es)`,
then without `es`; statics and constructors with `dom::ExecutionContext&` first, then without), so a class
may take or omit ExceptionState. A member whose C++ is missing is a static_assert failure in a strict
manifest and is not installed in a lenient one.
"""

import keyword

from .manifest import member_key
from .types import (EVENT_HANDLER_TYPES, FileOut, Mapper, Unbindable, cpp_string, enum_value_name, ident)

CPP_KEYWORDS = {
    "alignas", "alignof", "and", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch", "char", "class",
    "compl", "concept", "const", "consteval", "constexpr", "constinit", "continue", "default", "delete", "do",
    "double", "else", "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if",
    "inline", "int", "long", "mutable", "namespace", "new", "noexcept", "not", "nullptr", "operator", "or",
    "private", "protected", "public", "register", "requires", "return", "short", "signed", "sizeof", "static",
    "struct", "switch", "template", "this", "throw", "true", "try", "typedef", "typeid", "typename", "union",
    "unsigned", "using", "virtual", "void", "volatile", "while", "xor",
}


def cpp_name(name):
    return name + "_" if name in CPP_KEYWORDS else name


def cap(name):
    return name[:1].upper() + name[1:]


def special_key(m):
    """"indexedGetter", "namedSetter", ...: WebIDL section 2.5.6, an indexed special operation's first argument
    is `unsigned long`, a named one's DOMString (whether or not the operation also has an identifier)."""
    first = m.args[0].type if m.args else None
    indexed = first is not None and first.union is None and first.name == "unsigned long"
    return ("indexed" if indexed else "named") + cap(m.special)


REFLECT_FLAGS = ("Reflect", "ReflectPositive", "ReflectPositiveWithFallback")
REFLECT_NUMERIC = ("ReflectDefault", "ReflectRange", "ReflectPositive", "ReflectPositiveWithFallback")


class GenError(Exception):
    pass


class Bound:
    """A member (or overload set) bound on one interface."""

    def __init__(self, members, claim, key):
        self.members = members  # overloads (one entry for attributes, constants)
        self.claim = claim
        self.key = key

    @property
    def m(self):
        return self.members[0]


class Generator:
    def __init__(self, model, manifests, assignment, subdir="bindings", header_prefix="generated"):
        self.model = model
        self.m = manifests
        self.a = assignment
        self.subdir = subdir
        self.inc = "%s/%s" % (header_prefix, subdir)
        model.hidden = lambda n: (n in model.interfaces and model.interfaces[n].kind == "interface" and
                                  n not in manifests.interfaces and n not in manifests.globals and n != "WindowProxy")
        self.mapper = Mapper(model, manifests, self)
        self.dictionaries_to_js = set()
        self.unclaimed = []   # report lines
        self.blocked = []     # (interface, member, reason)
        self.files = {}       # relative path (under out-dir) -> content
        self.modules = set()
        self.interface_files = []  # (module, interface name, kind)

    # --- driver ------------------------------------------------------------------------------------------

    def exposed_interfaces(self):
        return sorted(self.a.exposed)

    def module_of(self, claim):
        return claim.module

    def source_list(self):
        out = []
        mods = set()
        for name in self.exposed_interfaces():
            c = self.a.exposed[name]
            mods.add(c.module)
            if not c.custom:
                out.append("%s/%s/%s.cpp" % (self.subdir, c.module, name))
        for table in (self.m.dictionaries, self.m.enums, self.m.callbacks):
            for mp in table.values():
                mods.add(mp.module)
        for mod in sorted(mods):
            out.append("%s/%s/conversions.h" % (self.subdir, mod))
            out.append("%s/%s/conversions.cpp" % (self.subdir, mod))
        return sorted(out)

    def run(self):
        for name in self.exposed_interfaces():
            c = self.a.exposed[name]
            self.modules.add(c.module)
            if c.custom:
                self.interface_files.append((c.module, name, "custom"))
                continue
            it = self.model.interfaces[name]
            em = InterfaceEmitter(self, it, c)
            self.files["%s/%s/%s.cpp" % (self.subdir, c.module, name)] = em.emit()
            self.interface_files.append((c.module, name, em.install_kind))
        for table in (self.m.dictionaries, self.m.enums, self.m.callbacks):
            for mp in table.values():
                self.modules.add(mp.module)
        for mod in sorted(self.modules):
            h, cpp = ConversionsEmitter(self, mod).emit()
            self.files["%s/%s/conversions.h" % (self.subdir, mod)] = h
            self.files["%s/%s/conversions.cpp" % (self.subdir, mod)] = cpp
        self.emit_registry()
        return self.files

    def block(self, iface, member, reason, claim):
        if claim.strict:
            raise GenError("%s: %s.%s cannot be bound: %s" % (claim.file, iface, member, reason))
        self.blocked.append((iface, member, reason, claim.file))

    # --- registry (js.md section 6: installAll filling every WrapperTypeKey::info) --------------------------

    def ordered(self):
        """Exposed interfaces with every claimed ancestor first (interface objects link to their parent's)."""
        done, out = set(), []

        def visit(name):
            if name in done:
                return
            done.add(name)
            it = self.model.interfaces[name]
            for anc in it.ancestors()[1:]:
                if anc.name in self.a.exposed:
                    visit(anc.name)
                    break
            out.append(name)

        names = self.exposed_interfaces()
        for n in names:
            if self.model.interfaces[n].kind == "namespace":
                visit(n)
        for n in names:
            visit(n)
        return out

    def emit_registry(self):
        hdr = "// GENERATED FILE - DO NOT EDIT. Produced by tools/gen/gen_bindings.py.\n"
        kinds = {name: kind for _, name, kind in self.interface_files}
        w = [hdr, "#pragma once\n\n", "namespace web::js {\nstruct WrapperTypeInfo;\n}  // namespace web::js\n\n",
             "namespace web::bindings {\n\n",
             "// The WrapperTypeInfo of every generated (or custom) interface (js.md section 4).\n"]
        for name in self.exposed_interfaces():
            it = self.model.interfaces[name]
            if it.kind == "interface":
                w.append("extern const js::WrapperTypeInfo k%sWrapperTypeInfo;\n" % name)
        w.append("\n}  // namespace web::bindings\n")
        self.files["%s/wrapper_types.h" % self.subdir] = "".join(w)

        r = [hdr, "#pragma once\n\n", "namespace web::js {\nclass Realm;\n}  // namespace web::js\n\n",
             "namespace web::bindings {\n\n",
             "// Fills WrapperTypeKey::info of every bound C++ class with its generated js::WrapperTypeInfo\n",
             "// (ARCHITECTURE.md 6.2). Idempotent.\n", "void registerWrapperTypes();\n",
             "// Defines every exposed interface object on the realm's global, eagerly (js.md 2 step 3).\n",
             "void installAll(js::Realm& realm);\n",
             "constexpr unsigned kClaimedInterfaceCount = %d;\n" % len(self.a.exposed),
             "\n}  // namespace web::bindings\n"]
        self.files["%s/registry.h" % self.subdir] = "".join(r)

        c = [hdr, '#include "%s/registry.h"\n\n' % self.inc, '#include "%s/wrapper_types.h"\n' % self.inc,
             '#include "bindings/support/support.h"\n\n', "namespace web::bindings {\n\n"]
        order = self.ordered()
        for name in order:
            c.append("void register%s();\nvoid install%s(js::Realm& realm);\n" % (name, name))
        c.append("\nvoid registerWrapperTypes() {\n  static bool done = false;\n  if (done) return;\n  done = true;\n")
        for name in order:
            c.append("  register%s();\n" % name)
        c.append("}\n\nvoid installAll(js::Realm& realm) {\n  registerWrapperTypes();\n  support::beginRealm(realm);\n")
        for name in order:
            c.append("  install%s(realm);\n" % name)
        c.append("}\n\n}  // namespace web::bindings\n")
        self.files["%s/registry.cpp" % self.subdir] = "".join(c)

        u = ["# GENERATED FILE - DO NOT EDIT. Produced by tools/gen/gen_bindings.py.",
             "# Reviewed by every status-wN package (WORKPLAN.md rule 10).", "#",
             "# [interface] IDL interfaces, namespaces and mixins that no manifest claims (not exposed).",
             "# [member] members of exposed interfaces whose IDL fragment no manifest claims (not exposed).",
             "# [blocked] claimed members of lenient manifests that use a type without a C++ mapping."]
        claimed = set(self.a.exposed) | {c.target for c in self.m.partials} | set(self.m.callbacks)
        for name in self.a.exposed:  # mixins whose members an exposed interface binds
            it = self.model.interfaces[name]
            for m in it.all_members:
                if m.origin.mixin and (name, id(m)) in self.a.claim_of:
                    claimed.add(m.origin.mixin)
        for name in sorted(set(self.model.interfaces) | set(self.model.mixins)):
            if name not in claimed:
                it = self.model.interfaces.get(name) or self.model.mixins.get(name)
                u.append("[interface]\t%s\t%s" % (name, ",".join(sorted(it.files))))
        for iface, key, file, fragment in sorted(self.a.unclaimed, key=lambda x: (x[0], x[1] or "", x[2])):
            u.append("[member]\t%s.%s\t%s\t%s" % (iface, key, file, fragment))
        for iface, member, reason, file in sorted(set(self.blocked)):
            u.append("[blocked]\t%s.%s\t%s\t%s" % (iface, member, reason, file))
        self.files["%s/unclaimed.txt" % self.subdir] = "\n".join(u) + "\n"


# --- per-interface emission -------------------------------------------------------------------------------

class InterfaceEmitter:
    def __init__(self, gen, it, claim):
        self.gen = gen
        self.model = gen.model
        self.mp = gen.mapper
        self.it = it
        self.c = claim
        self.out = FileOut()
        self.fns = []        # member function code
        self.entries = []    # static JSCFunctionListEntry definitions
        self.proto_installs = []
        self.iface_installs = []
        self.unforgeable_installs = []
        self.post_proto = []  # code after entries in installPrototype
        self.counter = 0
        self.install_kind = it.kind
        self.is_global = it.ext_attrs.has("Global")
        self.prefix_name = it.name
        self.info = "k%sWrapperTypeInfo" % it.name
        self.same_object_index = self._same_object_base()
        self.unscopables = []
        self.special = {}    # indexedGetter -> Bound, ...
        self.has_length_attr = False
        self.exposure = self.model.interface_exposure(it)
        self.secure = it.ext_attrs.has("SecureContext")
        self.json_attrs = []
        self.lifts = {}
        self.lift_code = []
        self.op_fns = {}
        self.fallbacks = set()

    # --- helpers ---------------------------------------------------------------------------------------

    def uid(self, base):
        self.counter += 1
        return "%s_%d" % (ident(base), self.counter)

    def _same_object_base(self):
        n = 0
        for anc in self.it.ancestors()[1:]:
            n += sum(1 for m in anc.all_members if m.kind == "attribute" and m.ext_attrs.has("SameObject"))
        return n

    def target_class(self, claim):
        if claim.kind == "partial" and claim.cls:
            return claim.cls
        return self.c.cls or "support::NoClass"

    def is_global_mixin_member(self, claim):
        return claim.kind == "partial" and claim.free_ns and self.is_global

    def member_guard(self, m):
        """A C++ condition for per-member exposure (WebIDL section 3.3.7) or None when the interface's holds."""
        mask = self.model.member_exposure(self.it, m)
        secure = self.model.member_secure_context(self.it, m)
        if mask == self.exposure and secure == self.secure:
            return None
        return "support::exposedIn(realm, %d, %s)" % (mask, "true" if secure else "false")

    def prefix(self, kind, name):
        """Chrome's error message prefix for this member."""
        if kind == "op":
            return "Failed to execute '%s' on '%s': " % (name, self.it.name)
        if kind == "get":
            return "Failed to read the '%s' property from '%s': " % (name, self.it.name)
        if kind == "set":
            return "Failed to set the '%s' property on '%s': " % (name, self.it.name)
        return "Failed to construct '%s': " % self.it.name

    # --- collection ----------------------------------------------------------------------------------------

    def collect(self):
        """Groups claimed members (WebIDL section 3.7: one property per identifier; overloads together)."""
        groups = {}
        order = []
        members = self.it.members if self.it.kind == "namespace" else self.it.all_members
        for m in members:
            claim = self.gen.a.claim_of.get((self.it.name, id(m)))
            if claim is None:
                continue
            if self.model.member_cross_origin_isolated(self.it, m):
                continue  # [CrossOriginIsolated]: crossOriginIsolated is false (js.md section 5)
            if self.model.member_exposure(self.it, m) == 0:
                continue
            key = member_key(m)
            if claim.override(key).get("hidden"):
                continue  # in webref's IDL, not in Chrome (HTMLElement.headingOffset, headingReset, accessKeyLabel)
            if m.kind == "operation":
                gk = ("op", m.static, m.name) if m.name else ("special", key)
            elif m.kind == "constructor":
                gk = ("ctor",)
            else:
                gk = (m.kind, m.static, m.name or key)
            if gk not in groups:
                groups[gk] = Bound([], claim, key)
                order.append(gk)
            b = groups[gk]
            if b.claim is not claim:
                raise GenError("%s: overloads of %s.%s are claimed by both %s and %s"
                               % (claim.file, self.it.name, m.name, b.claim.file, claim.file))
            b.members.append(m)
        return [groups[k] for k in order], groups

    # --- emission -------------------------------------------------------------------------------------------

    def emit(self):
        bounds, groups = self.collect()
        kind = self.it.kind
        if kind == "callback interface":
            return self.emit_callback_interface(bounds)
        for b in bounds:
            m = b.m
            if m.kind == "attribute" and m.name == "length" and not m.static:
                self.has_length_attr = True
        if kind == "interface":
            self.inherit_specials()
        for b in bounds:
            try:
                self.emit_bound(b)
            except Unbindable as e:
                self.gen.block(self.it.name, b.key or "?", str(e), b.claim)
        if kind == "namespace":
            return self.finish_namespace()
        # WebIDL section 3.7.9: an interface with an indexed property getter and an integer `length` attribute, and
        # no iterable<> / maplike / setlike, gets %Array.prototype.values% as its @@iterator.
        if kind == "interface" and self.has_length_attr and not self.is_global and \
                any(b.m.kind == "operation" and b.m.special == "getter" and special_key(b.m) == "indexedGetter" for b in bounds) and \
                not any(b.m.kind in ("iterable", "async_iterable", "maplike", "setlike") for b in bounds):
            self.post_proto.append("  support::installArrayIterator(realm, proto);\n")
        return self.finish_interface(groups)

    def inherit_specials(self):
        """WebIDL section 3.9: an interface supports indexed or named properties when it or any inherited interface
        declares the getter. Special operations (and a `length` attribute) of the ancestors that a manifest claims
        are inherited unless this interface declares its own of the same kind (a derived getter shadows)."""
        for anc in self.it.ancestors()[1:]:
            for m in anc.all_members:
                claim = self.gen.a.claim_of.get((anc.name, id(m)))
                if claim is None:
                    continue
                if m.kind == "attribute" and m.name == "length" and not m.static:
                    self.has_length_attr = True
                if m.kind == "operation" and m.special:
                    self.special.setdefault(special_key(m), Bound([m], claim, member_key(m)))

    def check_special(self, m):
        """WebIDL section 2.5.6: getters and deleters take one argument, setters two; the first is
        `unsigned long` (indexed) or DOMString (named)."""
        want = 2 if m.special == "setter" else 1
        first = self.model.resolve(m.args[0].type) if m.args else None
        if len(m.args) != want or any(a.optional or a.variadic for a in m.args) or first is None or \
                first.union is not None or first.name not in ("unsigned long", "DOMString"):
            raise GenError("%s: %s.%s: a %s takes %d argument(s), the first unsigned long or DOMString"
                           % (m.origin.file if m.origin else "?", self.it.name, m.name or m.special, m.special, want))

    def emit_bound(self, b):
        m = b.m
        if m.kind == "operation" and m.special:
            for x in b.members:
                self.check_special(x)
        if m.kind == "const":
            self.emit_const(b)
        elif m.kind == "attribute":
            self.emit_attribute(b)
        elif m.kind == "operation" and m.name:
            self.emit_operation(b)
            if m.special:
                self.special[special_key(m)] = b
            if m.stringifier:
                self.emit_stringifier(b)
        elif m.kind == "operation":  # unnamed specials / stringifier
            if m.stringifier:
                self.emit_stringifier(b)
            else:
                self.special[special_key(m)] = b
        elif m.kind == "stringifier":
            self.emit_stringifier(b)
        elif m.kind == "constructor":
            self.ctor = b
        elif m.kind == "iterable":
            self.emit_iterable(b)
        elif m.kind == "async_iterable":
            self.emit_async_iterable(b)
        elif m.kind in ("maplike", "setlike"):
            self.emit_maplike(b)
        if m.ext_attrs.has("Unscopable") and m.name:
            self.unscopables.append(m.name)

    # --- calls ---------------------------------------------------------------------------------------

    def call_forms(self, b, kind, name, args):
        """C++ call expressions to try in order (js.md section 6 conventions); placeholders self, context,
        realm, es. kind: get, set, op, static_get, static_set, static, ctor, factory."""
        claim = b.claim
        ov = claim.override(b.key)
        if kind in ("get", "static_get"):
            meth = ov.get("get") or ov.get("impl") or cpp_name(name)
        elif kind in ("set", "static_set"):
            meth = ov.get("set") or "set" + cap(name)
        elif kind == "ctor":
            meth = ov.get("impl") or "create"
        elif kind == "factory":
            meth = ov.get("impl") or "create" + name
        else:
            meth = ov.get("impl") or cpp_name(name)
        static = kind.startswith("static") or kind in ("ctor", "factory") or self.it.kind == "namespace"
        free = "::" in meth or bool(claim.free_ns)
        if free and "::" not in meth:
            meth = "%s::%s" % (claim.free_ns, meth)

        if free and not claim.strict:
            self.missing_fallback(meth)
        if free:
            # A free function is lifted into a generic lambda called through support::dep<decltype(self)>,
            # so every form is a dependent expression: a form that does not match makes its requires-
            # expression false instead of being a hard error at definition time.
            meth = "support::dep<decltype(self)>(%s)" % self.lift(meth)

        def call(f, *lead):
            return ["%s(%s)" % (f, ", ".join(list(lead) + args + ["es"])), "%s(%s)" % (f, ", ".join(list(lead) + args))]

        if static and not free:
            first = "realm" if (kind == "ctor" and claim.constructor_context == "realm") else "context"
            return call("T::" + meth, first) + call("T::" + meth)
        if static:
            return call(meth, "context") + call(meth)
        if free:
            first, second = ("context", "self") if self.is_global_mixin_member(claim) else ("self", "context")
            return call(meth, first) + call(meth, second)
        return call("self." + meth)

    def missing_fallback(self, callee):
        """Lenient manifests: declares `template <class... A> void f(support::MissingTag, A&&...)` in the free
        function's namespace, so a function the module has not written yet still names something and its call
        forms fail by substitution (the member is then not installed) instead of by a failed qualified lookup.
        Only for lowercase (namespace) qualifiers: the codebase's classes are CamelCase."""
        if "::" not in callee:
            return
        ns, name = callee.rsplit("::", 1)
        ns = ns.lstrip(":")
        if not ns or not all(part[:1].islower() for part in ns.split("::")) or callee in self.fallbacks:
            return
        self.fallbacks.add(callee)
        self.lift_code.insert(0, "}  // namespace\n}  // namespace web::bindings\nnamespace %s {\n"
                                 "template <class... A>\nvoid %s(::web::bindings::support::MissingTag, A&&...);\n"
                                 "}  // namespace %s\nnamespace web::bindings {\nnamespace {\n" % (ns, name, ns))

    def lift(self, callee):
        """A generic lambda forwarding to the (possibly overloaded) free function `callee`; substitution failure
        in its return type keeps a non-matching call form SFINAE-friendly."""
        name = self.lifts.get(callee)
        if name is None:
            name = self.lifts[callee] = "kLift%d" % len(self.lifts)
            self.lift_code.append(
                "[[maybe_unused]] constexpr auto %s = [](auto&&... xs) -> decltype(%s(static_cast<decltype(xs)&&>(xs)...)) {\n"
                "  return %s(static_cast<decltype(xs)&&>(xs)...);\n};\n" % (name, callee, callee))
        return name

    def call_lambda(self, forms, what, claim):
        """A generic lambda trying `forms` in order (a requires-expression each)."""
        lines = ["  auto call = [&](auto& self, [[maybe_unused]] auto& context) -> decltype(auto) {\n"]
        for i, f in enumerate(forms):
            lines.append("    %sif constexpr (requires { %s; }) {\n      return %s;\n    }" % ("" if i == 0 else "else ", f, f))
        lines.append(" else {\n      static_assert(support::kDependentFalse<decltype(self)>, %s);\n    }\n  };\n"
                     % cpp_string("%s: no C++ member matches %s (manifest %s)" % (what, forms[0], claim.file)))
        return "".join(lines)

    def has_check(self, forms, arg_decls, name):
        """`template <class T, class C> constexpr bool kHasN` over the same forms (lenient installs)."""
        params = ", ".join(["T& self", "C& context", "ExceptionState& es", "js::Realm& realm"] + arg_decls)
        conds = " ||\n    ".join("requires(%s) { %s; }" % (params, f) for f in forms)
        v = self.uid("kHas_" + name)
        self.fns.append("template <class T, class C = dom::ExecutionContext>\nconstexpr bool %s =\n    %s;\n" % (v, conds))
        return v

    # --- arguments (WebIDL section 3.6.8 overload resolution, section 3.7.6 operations) -----------------

    def convert_args(self, args, ext_mode, fail, prefix, start=0):
        """Code converting argv into a0..aN for one overload; returns (code, names, decls)."""
        code, names, decls = [], [], []
        for i, arg in enumerate(args):
            t = arg.type
            name = "a%d" % i
            mode = self.buffer_mode(ext_mode)
            ext = arg.ext_attrs
            if arg.variadic:
                elem = self.mp.cpp(t, self.out, mode)
                fn = self.mp.converter(t, self.out, "elem", ext, mode)
                code.append("  std::vector<%s> %s;\n  for (int k = %d; k < argc; ++k) {\n    %s.push_back(%s(ctx, argv[k], es));\n"
                            "    if (es.hadException()) {\n      support::prefixException(es, %s);\n      %s\n    }\n  }\n"
                            % (elem, name, i, name, fn, cpp_string(prefix), fail))
                decls.append("std::vector<%s> %s" % (elem, name))
            elif arg.optional and arg.default is None:
                ctype = self.mp.arg_cpp(t, True, self.out, mode)
                fn = self.mp.converter(t, self.out, "argopt", ext, mode)
                cat = self.mp.category(t)
                if cat == "dictionary":
                    code.append("  %s %s = %s(ctx, support::arg(argc, argv, %d), es);\n" % (ctype, name, fn, i))
                else:
                    code.append("  %s %s{};\n  if (!support::missing(argc, argv, %d)) %s = %s(ctx, argv[%d], es);\n"
                                % (ctype, name, i, name, fn, i))
                code.append("  if (es.hadException()) {\n    support::prefixException(es, %s);\n    %s\n  }\n"
                            % (cpp_string(prefix), fail))
                decls.append("%s %s" % (ctype, name))
            else:
                ctype = self.mp.arg_cpp(t, False, self.out, mode)
                fn = self.mp.converter(t, self.out, "arg", ext, mode)
                if arg.optional:
                    d = self.mp.default_expr(t, arg.default, self.out)
                    if d is None:
                        code.append("  %s %s = %s(ctx, support::arg(argc, argv, %d), es);\n" % (ctype, name, fn, i))
                    else:
                        code.append("  %s %s = support::missing(argc, argv, %d) ? %s(%s) : %s(ctx, argv[%d], es);\n"
                                    % (ctype, name, i, ctype, d, fn, i))
                else:
                    code.append("  %s %s = %s(ctx, support::arg(argc, argv, %d), es);\n" % (ctype, name, fn, i))
                code.append("  if (es.hadException()) {\n    support::prefixException(es, %s);\n    %s\n  }\n"
                            % (cpp_string(prefix), fail))
                decls.append("%s %s" % (ctype, name))
            names.append(self.pass_arg(t, name, arg))
        return "".join(code), names, decls

    def pass_arg(self, t, name, arg):
        cat = self.mp.category(t)
        ctype = self.mp.arg_cpp(t, arg.optional and arg.default is None and not arg.variadic, self.out)
        if ctype == "support::OptString" and not arg.variadic:
            # A const holder makes OptString's own conversion functions (non-templates) win over
            # std::optional<String>'s converting constructor template, so null stays std::nullopt.
            return "std::as_const(%s)" % name
        if cat in ("string", "sequence", "frozen", "record", "union", "dictionary", "buffer", "any", "object") and \
                not ctype.startswith("support::"):
            return "std::move(%s)" % name
        if arg.variadic:
            return "std::move(%s)" % name
        return name

    def buffer_mode(self, ov):
        return (ov or {}).get("bufferMode") or self.c.buffer_mode

    def required_count(self, args):
        n = 0
        for a in args:
            if a.optional or a.variadic:
                break
            n += 1
        return n

    # --- operations ------------------------------------------------------------------------------------

    def emit_operation(self, b):
        m = b.m
        name = m.name
        static = m.static or self.it.kind == "namespace"
        ov = b.claim.override(b.key)
        fn = self.uid("op_" + name)
        self._last_has = None
        if ov.get("custom"):
            fn = self.custom_decl("%s_%s" % (self.it.name, name), "op")
        elif b.key in b.claim.unimplemented or ov.get("unimplemented"):
            fn = self.unimplemented_fn("%s.%s" % (self.it.name, name), "op")
        elif m.ext_attrs.has("Default") and name == "toJSON":
            fn = self.emit_default_tojson(b)
        else:
            fn = self.emit_overloads(b, fn, "static" if static else "op", name)
            if fn is None:
                return
            if not static:
                self.op_fns[name] = fn
        length = min(self.required_count(x.args) for x in b.members)
        unforgeable = m.ext_attrs.has("LegacyUnforgeable") or self.it.ext_attrs.has("LegacyUnforgeable")
        flags = "JS_PROP_ENUMERABLE" if unforgeable else "JS_PROP_C_W_E"
        entry = self.uid("kE_" + name)
        self.entries.append("[[maybe_unused]] const JSCFunctionListEntry %s = JS_CFUNC_DEF2(%s, %d, %s, %s);\n"
                            % (entry, cpp_string(name), length, fn, flags))
        guard = self.member_guard(m)
        has = getattr(self, "_last_has", None)
        install = self.guarded("support::install(ctx, %%s, %s);\n" % entry, guard, has, self.target_class(b.claim))
        if static:
            self.iface_installs.append(install % "object")
        elif unforgeable or self.is_global:
            self.unforgeable_installs.append(install % "instance")
        else:
            self.proto_installs.append(install % "proto")
        self._last_has = None

    def guarded(self, stmt, guard, has, cls=None):
        s = "  " + stmt
        if guard:
            s = "  if (%s) %s" % (guard, stmt)
        if has:
            s = "  if constexpr (%s<%s>) {\n  %s  }\n" % (has, cls, s)
        return s

    def emit_overloads(self, b, fn, kind, name):
        """WebIDL section 3.6.8: the effective overload set and the overload resolution algorithm, compiled to
        a dispatch on argument count and then on the JS type of the distinguishing argument."""
        overloads = b.members
        promise = overloads[0].type is not None and kind not in ("ctor", "factory") and \
            all(self.mp.category(x.type) == "promise" for x in overloads)
        fail = "return support::fail(ctx, es, %s);" % ("true" if promise else "false")
        prefix = self.prefix("ctor" if kind in ("ctor", "factory") else "op", name)
        bodies, has_names = [], []
        for i, ov_m in enumerate(overloads):
            body_fn, has = self.emit_overload_body(b, ov_m, kind, name, i, promise, prefix)
            bodies.append(body_fn)
            has_names.append(has)
        lenient_has = [h for h in has_names if h]
        static = kind in ("static", "ctor")
        constructing = kind in ("ctor", "factory")
        sig = ("JSValue %s(JSContext* ctx, JSValueConst %s, int argc, JSValueConst* argv)"
               % (fn, "newTarget" if constructing else "thisVal"))
        lines = ["template <class T>\n%s {\n" % sig]
        if constructing:
            lines.append("  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, %s);\n"
                         % cpp_string(self.it.name))
        lines.append("  js::BindingCallScope callScope(ctx);\n  ExceptionState es;\n")
        min_req = min(self.required_count(x.args) for x in overloads)
        if min_req > 0:
            lines.append("  if (argc < %d) {\n    support::notEnoughArguments(es, %s, %d, argc);\n    %s\n  }\n"
                         % (min_req, cpp_string(prefix), min_req, fail))
        self_arg = "newTarget" if constructing else "thisVal"
        if len(overloads) == 1:
            lines.append("  return %s<T>(ctx, %s, argc, argv, es);\n}\n" % (bodies[0], self_arg))
        else:
            lines.append(self.dispatch(overloads, bodies, self_arg, fail, prefix))
            lines.append("}\n")
        self.fns.append("".join(lines))
        if not b.claim.strict and has_names and all(has_names):
            self._last_has = has_names[0] if len(has_names) == 1 else self.combine_has(has_names)
        else:
            self._last_has = None
        return "%s<%s>" % (fn, self.target_class(b.claim))

    def combine_has(self, names):
        v = self.uid("kHasAll")
        self.fns.append("template <class T, class C = dom::ExecutionContext>\nconstexpr bool %s = %s;\n"
                        % (v, " && ".join("%s<T, C>" % n for n in names)))
        return v

    def emit_overload_body(self, b, m, kind, name, index, promise, prefix):
        fail = "return support::fail(ctx, es, %s);" % ("true" if promise else "false")
        fn = self.uid("call_%s_%d" % (name, index))
        ov = b.claim.override(b.key)
        conv, names, decls = self.convert_args(m.args, ov, fail, prefix)
        forms = self.call_forms(b, kind, name, names)
        has = None if b.claim.strict else self.has_check(forms, decls, name)
        constructing = kind in ("ctor", "factory")
        lines = ["template <class T>\nJSValue %s(JSContext* ctx, JSValueConst %s, [[maybe_unused]] int argc, "
                 "[[maybe_unused]] JSValueConst* argv, ExceptionState& es) {\n"
                 % (fn, "newTarget" if constructing else "thisVal")]
        if has:
            lines.append("  if constexpr (!%s<T>) {\n    return JS_UNDEFINED;\n  } else {\n" % has)
        if kind == "op":
            lines.append("  T* self = support::thisAs<T>(ctx, thisVal, &%s, es);\n  if (!self) %s\n" % (self.info, fail))
            target = "*self"
        else:
            lines.append("  struct NoSelf {} noSelf;\n")
            target = "noSelf"
        lines.append(conv)
        uses_context = any("context" in f for f in forms)
        if any("realm" in f for f in forms):
            lines.append("  [[maybe_unused]] js::Realm& realm = support::currentRealm(ctx);\n")
        lines.append(self.call_lambda(forms, "%s.%s" % (self.it.name, name), b.claim))
        if m.ext_attrs.has("CEReactions"):
            lines.append("  js::CEReactionsScope ceReactions;\n")
        call = "call(%s, %s)" % (target, "support::executionContext(ctx)" if uses_context else "es")
        # Chrome prefixes every exception the C++ call records ("Failed to execute 'op' on 'I': ...").
        pfail = "{\n    support::prefixException(es, %s);\n    %s\n  }" % (cpp_string(prefix), fail)
        if constructing:
            lines.append("  decltype(auto) r = %s;\n  if (es.hadException()) %s\n" % (call, pfail))
            lines.append("  return support::constructed(ctx, newTarget, %s, r);\n" % self.info)
        else:
            ret = m.type
            if ret is None or self.mp.category(ret) == "undefined":
                lines.append("  if constexpr (std::is_void_v<decltype(%s)>) {\n    %s;\n  } else {\n"
                             "    [[maybe_unused]] decltype(auto) r = %s;\n  }\n" % (call, call, call))
                lines.append("  if (es.hadException()) %s\n  return JS_UNDEFINED;\n" % pfail)
            else:
                to_js = self.mp.to_js(ret, "r", self.out, "resultRealm")
                realm = "support::relevantRealm(ctx, thisVal)" if kind == "op" else "support::currentRealm(ctx)"
                lines.append("  decltype(auto) r = %s;\n  if (es.hadException()) %s\n"
                             "  [[maybe_unused]] js::Realm& resultRealm = %s;\n"
                             "  return support::finish(ctx, es, %s, %s);\n"
                             % (call, pfail, realm, to_js, "true" if promise else "false"))
        if has:
            lines.append("  }\n")
        lines.append("}\n")
        self.fns.append("".join(lines))
        return fn, has

    def dispatch(self, overloads, bodies, self_arg, fail, prefix):
        """WebIDL section 3.6.8 steps 2-12 for the generated overload set."""
        maxarg = 0
        variadic = False
        for m in overloads:
            maxarg = max(maxarg, len(m.args))
            variadic = variadic or any(a.variadic for a in m.args)
        lines = ["  int n = argc < %d ? argc : %d;\n" % (maxarg, maxarg)]
        lines.append("  switch (n) {\n")
        for count in range(maxarg, -1, -1):
            entries = []  # (overload index, types list, optionality list)
            for i, m in enumerate(overloads):
                req = self.required_count(m.args)
                n_args = len(m.args)
                has_var = n_args and m.args[-1].variadic
                if req <= count <= n_args or (has_var and count >= n_args - 1):
                    types, opts = [], []
                    for k in range(count):
                        a = m.args[min(k, n_args - 1)]
                        types.append(a.type)
                        opts.append("variadic" if a.variadic else "optional" if a.optional else "required")
                    entries.append((i, types, opts))
            if not entries:
                continue
            lines.append("    case %d: {\n" % count)
            if len(entries) == 1:
                lines.append("      return %s<T>(ctx, %s, argc, argv, es);\n    }\n" % (bodies[entries[0][0]], self_arg))
                continue
            d = self.distinguishing_index(entries)
            if d is None:
                lines.append("      return %s<T>(ctx, %s, argc, argv, es);\n    }\n" % (bodies[entries[0][0]], self_arg))
                continue
            lines.append("      JSValueConst v = argv[%d];\n" % d)
            lines.append(self.select(entries, d, bodies, self_arg))
            lines.append("      break;\n    }\n")
        lines.append("    default:\n      break;\n  }\n")
        lines.append("  es.throwTypeError(%s);\n  %s\n" % (cpp_string(prefix + "No function was found that matched "
                                                                     "the signature provided."), fail))
        return "".join(lines)

    def distinguishing_index(self, entries):
        n = len(entries[0][1])
        for k in range(n):
            if len({str(self.model.resolve(e[1][k])) for e in entries}) > 1:
                return k
        return None

    def select(self, entries, d, bodies, self_arg):
        """Section 3.6.8 step 12: the overload chosen by the JS type of V = args[d]."""
        out = []

        def call(i):
            return "return %s<T>(ctx, %s, argc, argv, es);" % (bodies[i], self_arg)

        def cat_of(t):
            t = self.model.resolve(t)
            if t.union is not None:
                return {self.mp.category(u) for u in self.model.flattened_union(t)[0]}, t, True
            return {self.mp.category(t)}, t, False

        def find(pred):
            for i, types, opts in entries:
                cats, t, _ = cat_of(types[d])
                if pred(cats, t, opts[d]):
                    return i
            return None

        def nullable_or_dict(cats, t, opt):
            if t.nullable or "dictionary" in cats:
                return True
            return t.union is not None and self.model.flattened_union(t)[1]

        # 12.1: undefined with an optional argument
        i = find(lambda c, t, o: o == "optional")
        if i is not None:
            out.append("      if (JS_IsUndefined(v)) %s\n" % call(i))
        # 12.2: null or undefined with a nullable type or a dictionary
        i = find(nullable_or_dict)
        if i is not None:
            out.append("      if (JS_IsNull(v) || JS_IsUndefined(v)) %s\n" % call(i))
        # 12.3: platform objects implementing an interface type of an entry
        for idx, types, opts in entries:
            cats, t, _ = cat_of(types[d])
            ts = self.model.flattened_union(t)[0] if t.union is not None else [t]
            for u in ts:
                if self.mp.category(u) == "interface":
                    out.append("      if (support::implementsInterface(ctx, v, %s)) %s\n"
                               % (self.mp.iface_info(u.name, self.out), call(idx)))
        # 12.4-12.6: buffer sources
        i = find(lambda c, t, o: "buffer" in c)
        if i is not None:
            out.append("      if (support::isBufferSource(v, 7, -1)) %s\n" % call(i))
        # 12.7: callable with a callback function type
        i = find(lambda c, t, o: "callback" in c)
        if i is not None:
            out.append("      if (JS_IsFunction(ctx, v)) %s\n" % call(i))
        # 12.8: objects with @@iterator and a sequence type
        i = find(lambda c, t, o: c & {"sequence", "frozen"})
        if i is not None:
            out.append("      if (JS_IsObject(v)) {\n        int it = support::hasIteratorMethod(ctx, v, es);\n"
                       "        if (it < 0) return support::fail(ctx, es, false);\n        if (it > 0) %s\n      }\n"
                       % call(i))
        # 12.9: other objects with a callback interface, dictionary, record or object type
        i = find(lambda c, t, o: c & {"callback interface", "dictionary", "record", "object"})
        if i is not None:
            out.append("      if (JS_IsObject(v)) %s\n" % call(i))
        # 12.10-12.12: booleans, numbers, bigints with the matching type
        for test, kinds in (("JS_IsBool(v)", {"boolean"}), ("JS_IsNumber(v)", {"integer", "float"}),
                            ("JS_IsBigInt(v)", {"bigint"})):
            i = find(lambda c, t, o, kinds=kinds: c & kinds)
            if i is not None:
                out.append("      if (%s) %s\n" % (test, call(i)))
        # 12.13-12.17: string, numeric, boolean, bigint and any fallbacks
        for kinds in ({"string", "enum"}, {"integer", "float"}, {"boolean"}, {"bigint"}, {"any"}):
            i = find(lambda c, t, o, kinds=kinds: c & kinds)
            if i is not None:
                out.append("      %s\n" % call(i))
                break
        return "".join(out)

    # --- attributes (WebIDL section 3.7.6) -------------------------------------------------------------

    def emit_attribute(self, b):
        m = b.m
        name = m.name
        ov = b.claim.override(b.key)
        static = m.static or self.it.kind == "namespace"
        getter_fn = self.uid("get_" + name)
        setter_fn = None
        has = None
        declared = m.type
        eh_kind = EVENT_HANDLER_TYPES.get(declared.name) if declared.union is None and not declared.generic else None
        reflect = ov.get("reflect") or (m.ext_attrs.get("Reflect").value if m.ext_attrs.has("Reflect") else None)
        if reflect is None and any(m.ext_attrs.has(n) for n in REFLECT_FLAGS):
            reflect = True
        # A manifest get / set / impl takes the member over from the generated reflection (HTML section 2.6.1 leaves the
        # algorithm to the IDL attribute's owner); a type that cannot be reflected as a string, number or element
        # (DOMTokenList, FrozenArray<Element>) is a plain accessor served by the module's C++ member.
        if reflect and (any(ov.get(k) for k in ("get", "set", "impl")) or self.reflect_kind(m.type) is None):
            reflect = None
        if ov.get("custom"):
            getter = self.custom_decl("%s_get_%s" % (self.it.name, name), "get")
            setter = None if m.readonly else self.custom_decl("%s_set_%s" % (self.it.name, name), "set")
        elif b.key in b.claim.unimplemented or ov.get("unimplemented"):
            getter = self.unimplemented_fn("%s.%s" % (self.it.name, name), "get")
            setter = None if m.readonly else self.unimplemented_fn("%s.%s" % (self.it.name, name), "set")
        else:
            getter, has = self.emit_getter(b, getter_fn, eh_kind, reflect)
            setter = None
            if not m.readonly:
                setter_fn = self.uid("set_" + name)
                setter, has_s = self.emit_setter(b, setter_fn, eh_kind, reflect)
                if has and has_s:
                    has = self.combine_has([has, has_s])
            elif m.ext_attrs.has("Replaceable"):
                setter = self.emit_special_setter(name, "support::replaceableSetter(ctx, thisVal, %s, value)"
                                                  % cpp_string(name), static)
            elif m.ext_attrs.has("PutForwards"):
                setter = self.emit_special_setter(name, "support::putForwards(ctx, thisVal, %s, %s, value)"
                                                  % (cpp_string(name), cpp_string(m.ext_attrs.get("PutForwards").value)),
                                                  static)
            elif m.ext_attrs.has("LegacyLenientSetter"):
                setter = self.emit_special_setter(name, "JS_UNDEFINED", static)
        if not static and self.default_json_type(m.type) and not m.static:
            self.json_attrs.append((name, getter))
        unforgeable = m.ext_attrs.has("LegacyUnforgeable") or self.it.ext_attrs.has("LegacyUnforgeable")
        flags = "JS_PROP_ENUMERABLE" if unforgeable else "JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE"
        entry = self.uid("kE_" + name)
        self.entries.append("[[maybe_unused]] const JSCFunctionListEntry %s = JS_CGETSET_DEF2(%s, %s, %s, %s);\n"
                            % (entry, cpp_string(name), getter, setter or "nullptr", flags))
        install = self.guarded("support::install(ctx, %%s, %s);\n" % entry, self.member_guard(m), has,
                               self.target_class(b.claim))
        if static:
            self.iface_installs.append(install % "object")
        elif unforgeable or self.is_global:
            self.unforgeable_installs.append(install % "instance")
        else:
            self.proto_installs.append(install % "proto")
        if m.stringifier:
            self.stringifier_attr = getter

    def emit_special_setter(self, name, expr, static):
        fn = self.uid("set_" + name)
        self.fns.append("JSValue %s(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {\n"
                        "  (void)ctx; (void)thisVal; (void)value;\n  return %s;\n}\n" % (fn, expr))
        return fn

    def emit_getter(self, b, fn, eh_kind, reflect):
        m = b.m
        name = m.name
        static = m.static or self.it.kind == "namespace"
        prefix = self.prefix("get", name)
        if reflect:
            attr = name.lower() if reflect is True else reflect
            forms = self.reflect_get_forms(b, m, attr, self.reflect_kind(m.type))
        else:
            forms = self.call_forms(b, "static_get" if static else "get", name, [])
        has = None if b.claim.strict else self.has_check(forms, [], name)
        lines = ["template <class T>\nJSValue %s(JSContext* ctx, JSValueConst thisVal) {\n" % fn]
        if has:
            lines.append("  if constexpr (!%s<T>) {\n    return JS_UNDEFINED;\n  } else {\n" % has)
        lines.append("  js::BindingCallScope callScope(ctx);\n  ExceptionState es;\n")
        promise = self.mp.category(m.type) == "promise"
        fail = "return support::fail(ctx, es, %s);" % ("true" if promise else "false")
        if not static:
            if m.ext_attrs.has("LegacyLenientThis"):
                lines.append("  if (!support::implementsInterface(ctx, thisVal, &%s)) return JS_UNDEFINED;\n" % self.info)
            lines.append("  T* self = support::thisAs<T>(ctx, thisVal, &%s, es);\n  if (!self) %s\n" % (self.info, fail))
            target = "*self"
        else:
            lines.append("  struct NoSelf {} noSelf;\n")
            target = "noSelf"
        uses_context = any("context" in f for f in forms)
        lines.append(self.call_lambda(forms, "%s.%s getter" % (self.it.name, name), b.claim))
        realm = "support::currentRealm(ctx)" if static else "support::relevantRealm(ctx, thisVal)"
        if eh_kind:
            to_js = "support::eventHandlerResultToJS(ctx, r)"
        else:
            to_js = self.mp.to_js(m.type, "r", self.out)
        compute = ("  auto compute = [&]() -> JSValue {\n    decltype(auto) r = call(%s, %s);\n"
                   "    if (es.hadException()) {\n      support::prefixException(es, %s);\n      %s\n    }\n"
                   "    [[maybe_unused]] js::Realm& realm = %s;\n    return support::finish(ctx, es, %s, %s);\n  };\n"
                   % (target, "support::executionContext(ctx)" if uses_context else "es", cpp_string(prefix), fail,
                      realm, to_js, "true" if promise else "false"))
        lines.append(compute)
        if m.ext_attrs.has("SameObject") and not static:
            idx = self.same_object_index
            self.same_object_index += 1
            lines.append("  return js::sameObject(ctx, thisVal, %d, [](JSContext*, void* data) -> JSValue {\n"
                         "    return (*static_cast<decltype(compute)*>(data))();\n  }, &compute);\n" % idx)
        else:
            lines.append("  return compute();\n")
        if has:
            lines.append("  }\n")
        lines.append("}\n")
        self.fns.append("".join(lines))
        return "%s<%s>" % (fn, self.target_class(b.claim)), has

    def reflect_kind(self, t):
        """The HTML section 2.6.1 / 2.6.2 reflection of an IDL type, or None when it has no generated reflection."""
        t = self.model.resolve(t)
        cat = self.mp.category(t)
        if cat == "boolean":
            return "boolean"
        if cat == "integer":
            return "unsigned" if t.name.startswith("unsigned") else "long"
        if cat == "float":
            return "double"
        if cat == "interface" and t.name == "Element":
            return "element"
        if cat != "string":
            return None
        return "nullableString" if t.nullable else "string"

    def reflect_spec(self, m, kind):
        """ReflectSpec initializer for [ReflectDefault] / [ReflectRange] / [ReflectPositive*], or None."""
        ea = m.ext_attrs
        if kind not in ("long", "unsigned", "double") or not any(ea.has(n) for n in REFLECT_NUMERIC):
            return None
        d = ea.get("ReflectDefault")
        r = ea.get("ReflectRange")
        lo, hi = (r.values() if r and len(r.values()) == 2 else (None, None))
        default = d.value if d and d.value is not None else (lo if lo is not None else "0")
        mode = "Positive" if ea.has("ReflectPositive") else "PositiveWithFallback" if ea.has("ReflectPositiveWithFallback") \
            else "Plain"
        low = lo if lo is not None else ("0" if kind == "unsigned" else "-2147483648")
        return "support::ReflectSpec{%s, %s, %s, support::ReflectSpec::%s}" % (default, low, hi if hi is not None else "2147483647", mode)

    def reflect_get_forms(self, b, m, attr, kind):
        if kind == "element":
            return ["support::reflectedElement(self, %s)" % cpp_string(attr)]
        spec = self.reflect_spec(m, kind)
        if spec:
            ctype = {"long": "int32_t", "unsigned": "uint32_t", "double": "double"}[kind]
            # The module's own C++ member first (shims that predate this), the generated numeric reflection last.
            return self.call_forms(b, "get", m.name, []) + \
                ["support::reflectGetNumber<%s>(self, %s, %s, %s)" % (ctype, cpp_string(attr), spec,
                                                                       "true" if kind == "double" else "false")]
        ctype = {"boolean": "bool", "long": "int32_t", "unsigned": "uint32_t", "double": "double"}.get(kind, "String")
        return ["static_cast<%s>(support::reflectGet(self, %s, %s))" % (ctype, cpp_string(attr), cpp_string(kind))]

    def reflect_set_forms(self, b, m, attr, kind, arg):
        if kind == "element":
            return ["support::setReflectedElement(self, %s, %s)" % (cpp_string(attr), arg)]
        spec = self.reflect_spec(m, kind)
        if spec:
            return self.call_forms(b, "set", m.name, [arg]) + \
                ["support::reflectSetNumber(self, %s, %s, %s, %s, es)" % (cpp_string(attr), arg, spec,
                                                                           "true" if kind == "double" else "false")]
        return ["support::reflectSet(self, %s, %s, %s, es)" % (cpp_string(attr), cpp_string(kind), arg)]

    def emit_setter(self, b, fn, eh_kind, reflect):
        m = b.m
        name = m.name
        static = m.static or self.it.kind == "namespace"
        prefix = self.prefix("set", name)
        ov = b.claim.override(b.key)
        cat = self.mp.category(m.type)
        lines_conv = []
        if eh_kind:
            ctype = "RefPtr<dom::EventListener>"
            lines_conv.append("  RefPtr<dom::EventListener> a0 = support::toEventHandler(ctx, value, "
                              "js::JSEventHandler::Kind::%s);\n" % eh_kind)
            decls = ["RefPtr<dom::EventListener> a0"]
        elif cat == "enum":
            # Section 3.7.6.1 step 5.4 (enumeration attributes): an invalid value is ignored.
            e = self.mp.cpp(m.type, self.out)
            base = e[len("std::optional<"):-1] if e.startswith("std::optional<") else e
            lines_conv.append("  %s a0{};\n" % e)
            if m.type.nullable:
                lines_conv.append("  if (!JS_IsNull(value)) {\n    %s inner{};\n    int ok = EnumTraits<%s>::fromJS(ctx, value, "
                                  "inner, es, false);\n    if (ok < 0) return support::fail(ctx, es, false);\n"
                                  "    if (ok == 0) return JS_UNDEFINED;\n    a0 = inner;\n  }\n" % (base, base))
            else:
                lines_conv.append("  int ok = EnumTraits<%s>::fromJS(ctx, value, a0, es, false);\n"
                                  "  if (ok < 0) return support::fail(ctx, es, false);\n"
                                  "  if (ok == 0) return JS_UNDEFINED;\n" % base)
            decls = ["%s a0" % e]
        else:
            mode = self.buffer_mode(ov)
            ctype = self.mp.arg_cpp(m.type, False, self.out, mode)
            conv = self.mp.converter(m.type, self.out, "arg", m.ext_attrs, mode, setter=True)
            lines_conv.append("  %s a0 = %s(ctx, value, es);\n  if (es.hadException()) {\n"
                              "    support::prefixException(es, %s);\n    return support::fail(ctx, es, false);\n  }\n"
                              % (ctype, conv, cpp_string(prefix)))
            decls = ["%s a0" % ctype]
        arg = "a0" if cat not in ("string", "sequence", "frozen", "record", "union", "dictionary", "any", "object") \
            or eh_kind or decls[0].startswith("support::") else "std::move(a0)"
        if decls[0].startswith("support::OptString"):
            arg = "std::as_const(a0)"
        if reflect:
            attr = name.lower() if reflect is True else reflect
            forms = self.reflect_set_forms(b, m, attr, self.reflect_kind(m.type), arg)
        else:
            forms = self.call_forms(b, "static_set" if static else "set", name, [arg])
        has = None if b.claim.strict else self.has_check(forms, decls, "set_" + name)
        lines = ["template <class T>\nJSValue %s(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {\n" % fn]
        if has:
            lines.append("  if constexpr (!%s<T>) {\n    return JS_UNDEFINED;\n  } else {\n" % has)
        lines.append("  js::BindingCallScope callScope(ctx);\n  ExceptionState es;\n")
        if not static:
            if m.ext_attrs.has("LegacyLenientThis"):
                lines.append("  if (!support::implementsInterface(ctx, thisVal, &%s)) return JS_UNDEFINED;\n" % self.info)
            lines.append("  T* self = support::thisAs<T>(ctx, thisVal, &%s, es);\n  if (!self) return support::fail(ctx, es, false);\n"
                         % self.info)
            target = "*self"
        else:
            lines.append("  struct NoSelf {} noSelf;\n")
            target = "noSelf"
        lines.extend(lines_conv)
        uses_context = any("context" in f for f in forms)
        lines.append(self.call_lambda(forms, "%s.%s setter" % (self.it.name, name), b.claim))
        if m.ext_attrs.has("CEReactions"):
            lines.append("  js::CEReactionsScope ceReactions;\n")
        call = "call(%s, %s)" % (target, "support::executionContext(ctx)" if uses_context else "es")
        lines.append("  if constexpr (std::is_void_v<decltype(%s)>) {\n    %s;\n  } else {\n"
                     "    [[maybe_unused]] decltype(auto) r = %s;\n  }\n" % (call, call, call))
        lines.append("  if (es.hadException()) {\n    support::prefixException(es, %s);\n    return support::fail(ctx, es, false);\n  }\n"
                     "  return JS_UNDEFINED;\n" % cpp_string(prefix))
        if has:
            lines.append("  }\n")
        lines.append("}\n")
        self.fns.append("".join(lines))
        return "%s<%s>" % (fn, self.target_class(b.claim)), has

    # --- custom / unimplemented ---------------------------------------------------------------------------

    def custom_decl(self, name, kind):
        """A member hand-written in src/bindings/custom/<module>/ (js.md section 6 "custom")."""
        sig = {"op": "JSValue %s(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv)",
               "get": "JSValue %s(JSContext* ctx, JSValueConst thisVal)",
               "set": "JSValue %s(JSContext* ctx, JSValueConst thisVal, JSValueConst value)"}[kind]
        self.custom_decls = getattr(self, "custom_decls", [])
        self.custom_decls.append(sig % ident(name) + ";\n")
        return "custom::%s" % ident(name)

    def unimplemented_fn(self, what, kind):
        fn = self.uid("unimplemented")
        params = {"op": "JSContext* ctx, JSValueConst, int, JSValueConst*", "get": "JSContext* ctx, JSValueConst",
                  "set": "JSContext* ctx, JSValueConst, JSValueConst"}[kind]
        self.fns.append("JSValue %s(%s) {\n  return support::throwNotSupported(ctx, %s);\n}\n"
                        % (fn, params, cpp_string(what)))
        return fn

    # --- constants (section 3.7.5) ----------------------------------------------------------------------

    def emit_const(self, b):
        m = b.m
        v = m.value
        entry = self.uid("kC_" + m.name)
        if v.kind == "bool":
            e = "JS_PROP_BOOL_DEF(%s, %s, JS_PROP_ENUMERABLE)" % (cpp_string(m.name), "true" if v.value else "false")
        elif v.kind == "int" and -(1 << 31) <= v.value < (1 << 31):
            e = "JS_PROP_INT32_DEF(%s, %d, JS_PROP_ENUMERABLE)" % (cpp_string(m.name), v.value)
        else:
            val = float(v.value)
            if val != val:
                lit = "std::numeric_limits<double>::quiet_NaN()"
            elif val in (float("inf"), float("-inf")):
                lit = ("-" if val < 0 else "") + "std::numeric_limits<double>::infinity()"
            else:
                lit = repr(val)
            e = "JS_PROP_DOUBLE_DEF(%s, %s, JS_PROP_ENUMERABLE)" % (cpp_string(m.name), lit)
        self.entries.append("[[maybe_unused]] const JSCFunctionListEntry %s = %s;\n" % (entry, e))
        # Constants are on both the interface object and the prototype (section 3.7.5).
        self.iface_installs.append("  support::install(ctx, object, %s);\n" % entry)
        if self.it.kind == "interface":
            self.proto_installs.append("  support::install(ctx, proto, %s);\n" % entry)

    # --- stringifier (section 3.7.7) --------------------------------------------------------------------

    def emit_stringifier(self, b):
        m = b.m
        if m.kind == "attribute":
            return  # emit_attribute records stringifier_attr; finish_interface installs toString
        fn = self.uid("toString")
        if m.kind == "operation" and m.name:
            forms = self.call_forms(b, "op", m.name, [])
        else:
            ov = b.claim.override("stringifier")
            meth = ov.get("impl") or "toString"
            if "::" in meth or b.claim.free_ns:
                q = meth if "::" in meth else "%s::%s" % (b.claim.free_ns, meth)
                forms = ["%s(self)" % q, "%s(self, es)" % q]
            else:
                forms = ["self.%s()" % meth, "self.%s(es)" % meth]
        body = ["template <class T>\nJSValue %s(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {\n" % fn,
                "  js::BindingCallScope callScope(ctx);\n  ExceptionState es;\n",
                "  T* self = support::thisAs<T>(ctx, thisVal, &%s, es);\n  if (!self) return support::fail(ctx, es, false);\n" % self.info,
                self.call_lambda(forms, "%s stringifier" % self.it.name, b.claim),
                "  decltype(auto) r = call(*self, es);\n  if (es.hadException()) return support::fail(ctx, es, false);\n",
                "  return support::stringToJS(ctx, r, false);\n}\n"]
        self.fns.append("".join(body))
        self.stringifier_fn = "%s<%s>" % (fn, self.target_class(b.claim))

    # --- iterable declarations (sections 3.7.9-3.7.12; js.md section 5 C++ contracts) -----------------------

    def emit_iterable(self, b):
        m = b.m
        T = self.target_class(b.claim)
        if m.key_type is None:
            # Value iterator: requires indexed properties (section 3.7.9); %Array.prototype% functions.
            self.post_proto.append("  js::installValueIterable(realm, proto);\n")
            return
        k = self.mp.to_js(m.key_type, "p.first", self.out, "realm")
        v = self.mp.to_js(m.value_type, "p.second", self.out, "realm")
        name = self.uid("PairOps")
        self.fns.append(
            "template <class T>\nstruct %s {\n"
            "  static size_t count(ScriptWrappable& object) { return static_cast<size_t>(static_cast<T&>(object).pairCount()); }\n"
            "  static bool pair(JSContext* ctx, ScriptWrappable& object, size_t index, JSValue* key, JSValue* value) {\n"
            "    decltype(auto) p = static_cast<T&>(object).pairAt(index);\n"
            "    [[maybe_unused]] js::Realm& realm = support::currentRealm(ctx);\n"
            "    *key = %s;\n    *value = %s;\n"
            "    if (JS_IsException(*key) || JS_IsException(*value)) {\n"
            "      JS_FreeValue(ctx, *key);\n      JS_FreeValue(ctx, *value);\n      return false;\n    }\n"
            "    return true;\n  }\n};\n"
            "const js::PairIterableOps k%s{&%s<%s>::count, &%s<%s>::pair};\n" % (name, k, v, name, name, T, name, T))
        self.post_proto.append("  js::installPairIterable(realm, proto, %s, k%s);\n" % (self.info, name))

    def emit_async_iterable(self, b):
        m = b.m
        T = self.target_class(b.claim)
        name = self.uid("AsyncOps")
        fail = "return nullptr;"
        conv, names, decls = self.convert_args(m.args, b.claim.override("asyncIterable"), fail,
                                               self.prefix("op", "values"))
        args = ", ".join(names + ["es"])
        self.fns.append(
            "template <class T>\nstruct %s {\n"
            "  static RefPtr<js::AsyncIteratorSource> create(JSContext* ctx, ScriptWrappable& object, "
            "[[maybe_unused]] int argc, [[maybe_unused]] JSValueConst* argv, ExceptionState& es) {\n"
            "%s    T& self = static_cast<T&>(object);\n"
            "    if constexpr (requires { self.createAsyncIterator(%s); }) return self.createAsyncIterator(%s);\n"
            "    else return self.createAsyncIterator(%s);\n  }\n};\n"
            "const js::AsyncIterableOps k%s{&%s<%s>::create, true};\n"
            % (name, conv.replace("\n  ", "\n    ").replace("  ", "    ", 1) if conv else "", args, args,
               ", ".join(names), name, name, T))
        self.post_proto.append("  js::installAsyncIterable(realm, proto, %s, k%s);\n" % (self.info, name))

    def emit_maplike(self, b):
        m = b.m
        T = self.target_class(b.claim)
        name = self.uid(m.kind.capitalize() + "Ops")
        ro = m.readonly
        if m.kind == "setlike":
            vconv = self.mp.converter(m.value_type, self.out, "elem")
            vjs = self.mp.to_js(m.value_type, "e[index]", self.out, "realm")
            code = [
                "template <class T>\nstruct %s {\n" % name,
                "  static size_t size(ScriptWrappable& o) { return static_cast<T&>(o).setlikeEntries().size(); }\n",
                "  static JSValue entryAt(JSContext* ctx, ScriptWrappable& o, size_t index) {\n"
                "    auto e = static_cast<T&>(o).setlikeEntries();\n    if (index >= e.size()) return JS_UNDEFINED;\n"
                "    [[maybe_unused]] js::Realm& realm = support::currentRealm(ctx);\n    return %s;\n  }\n" % vjs,
                "  static int has(JSContext* ctx, ScriptWrappable& o, JSValueConst value) {\n"
                "    ExceptionState es;\n    auto x = %s(ctx, value, es);\n"
                "    if (es.hadException()) {\n      js::throwException(ctx, es);\n      return -1;\n    }\n"
                "    return static_cast<T&>(o).setlikeHas(x) ? 1 : 0;\n  }\n" % vconv]
            if not ro:
                code.append(
                    "  static int add(JSContext* ctx, ScriptWrappable& o, JSValueConst value) {\n"
                    "    ExceptionState es;\n    auto x = %s(ctx, value, es);\n"
                    "    if (es.hadException()) {\n      js::throwException(ctx, es);\n      return -1;\n    }\n"
                    "    static_cast<T&>(o).setlikeAdd(std::move(x));\n    return 1;\n  }\n"
                    "  static int remove(JSContext* ctx, ScriptWrappable& o, JSValueConst value) {\n"
                    "    ExceptionState es;\n    auto x = %s(ctx, value, es);\n"
                    "    if (es.hadException()) {\n      js::throwException(ctx, es);\n      return -1;\n    }\n"
                    "    return static_cast<T&>(o).setlikeDelete(x) ? 1 : 0;\n  }\n"
                    "  static int clear(JSContext*, ScriptWrappable& o) {\n    static_cast<T&>(o).setlikeClear();\n    return 1;\n  }\n"
                    % (vconv, vconv))
            code.append("};\n")
            ops = ("&{0}<{1}>::size, &{0}<{1}>::entryAt, &{0}<{1}>::has, " +
                   ("nullptr, nullptr, nullptr" if ro else "&{0}<{1}>::add, &{0}<{1}>::remove, &{0}<{1}>::clear")).format(name, T)
            code.append("const js::SetlikeOps k%s{%s};\n" % (name, ops))
            self.fns.append("".join(code))
            self.post_proto.append("  js::installSetlike(realm, proto, %s, k%s);\n" % (self.info, name))
            return
        kconv = self.mp.converter(m.key_type, self.out, "elem")
        vconv = self.mp.converter(m.value_type, self.out, "elem")
        kjs = self.mp.to_js(m.key_type, "e[index].first", self.out, "realm")
        vjs = self.mp.to_js(m.value_type, "e[index].second", self.out, "realm")
        vjs_get = self.mp.to_js(m.value_type, "(*r)", self.out, "realm")
        code = [
            "template <class T>\nstruct %s {\n" % name,
            "  static size_t size(ScriptWrappable& o) { return static_cast<T&>(o).maplikeEntries().size(); }\n",
            "  static bool entryAt(JSContext* ctx, ScriptWrappable& o, size_t index, JSValue* key, JSValue* value) {\n"
            "    auto e = static_cast<T&>(o).maplikeEntries();\n"
            "    if (index >= e.size()) {\n      *key = JS_UNDEFINED;\n      *value = JS_UNDEFINED;\n      return true;\n    }\n"
            "    [[maybe_unused]] js::Realm& realm = support::currentRealm(ctx);\n"
            "    *key = %s;\n    *value = %s;\n    return !JS_IsException(*key) && !JS_IsException(*value);\n  }\n" % (kjs, vjs),
            "  static JSValue get(JSContext* ctx, ScriptWrappable& o, JSValueConst key) {\n"
            "    ExceptionState es;\n    auto k = %s(ctx, key, es);\n    if (es.hadException()) return js::throwException(ctx, es);\n"
            "    auto r = static_cast<T&>(o).maplikeGet(k);\n    if (!r) return JS_UNDEFINED;\n"
            "    [[maybe_unused]] js::Realm& realm = support::currentRealm(ctx);\n    return %s;\n  }\n" % (kconv, vjs_get),
            "  static int has(JSContext* ctx, ScriptWrappable& o, JSValueConst key) {\n"
            "    ExceptionState es;\n    auto k = %s(ctx, key, es);\n"
            "    if (es.hadException()) {\n      js::throwException(ctx, es);\n      return -1;\n    }\n"
            "    return static_cast<T&>(o).maplikeHas(k) ? 1 : 0;\n  }\n" % kconv]
        if not ro:
            code.append(
                "  static int set(JSContext* ctx, ScriptWrappable& o, JSValueConst key, JSValueConst value) {\n"
                "    ExceptionState es;\n    auto k = %s(ctx, key, es);\n    if (es.hadException()) {\n"
                "      js::throwException(ctx, es);\n      return -1;\n    }\n    auto v = %s(ctx, value, es);\n"
                "    if (es.hadException()) {\n      js::throwException(ctx, es);\n      return -1;\n    }\n"
                "    static_cast<T&>(o).maplikeSet(std::move(k), std::move(v));\n    return 1;\n  }\n"
                "  static int remove(JSContext* ctx, ScriptWrappable& o, JSValueConst key) {\n"
                "    ExceptionState es;\n    auto k = %s(ctx, key, es);\n    if (es.hadException()) {\n"
                "      js::throwException(ctx, es);\n      return -1;\n    }\n"
                "    return static_cast<T&>(o).maplikeDelete(k) ? 1 : 0;\n  }\n"
                "  static int clear(JSContext*, ScriptWrappable& o) {\n    static_cast<T&>(o).maplikeClear();\n    return 1;\n  }\n"
                % (kconv, vconv, kconv))
        code.append("};\n")
        ops = ("&{0}<{1}>::size, &{0}<{1}>::entryAt, &{0}<{1}>::get, &{0}<{1}>::has, " +
               ("nullptr, nullptr, nullptr" if ro else "&{0}<{1}>::set, &{0}<{1}>::remove, &{0}<{1}>::clear")).format(name, T)
        code.append("const js::MaplikeOps k%s{%s};\n" % (name, ops))
        self.fns.append("".join(code))
        self.post_proto.append("  js::installMaplike(realm, proto, %s, k%s);\n" % (self.info, name))

    # --- [Default] toJSON (section 3.7.8) -------------------------------------------------------------------

    def default_json_type(self, t):
        """Section 2.13 "JSON types": numeric, boolean, string types, nullable JSON types, sequences of them,
        `object`, and interfaces with a toJSON operation."""
        try:
            t = self.model.resolve(t)
            cat = self.mp.category(t)
        except Unbindable:
            return False
        if cat in ("boolean", "integer", "float", "string", "object", "enum"):
            return True
        if cat in ("sequence", "frozen"):
            return self.default_json_type(t.args[0])
        if cat == "interface":
            it = self.model.interfaces.get(t.name if t.name != "WindowProxy" else "Window")
            return it is not None and any(m.kind == "operation" and m.name == "toJSON"
                                          for a in it.ancestors() for m in a.all_members)
        return False

    def emit_default_tojson(self, b):
        fn = self.uid("toJSON")
        chain = []
        for anc in self.it.ancestors():
            if any(m.kind == "operation" and m.name == "toJSON" and m.ext_attrs.has("Default") for m in anc.all_members):
                chain.append(anc.name)
            else:
                break
        self.json_fn = "%sAddJSONAttributes" % self.it.name
        body = ["JSValue %s(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {\n" % fn,
                "  if (!support::implementsInterface(ctx, thisVal, &%s)) return JS_ThrowTypeError(ctx, \"Illegal invocation\");\n" % self.info,
                "  JSValue result = JS_NewObject(ctx);\n"]
        # Section 3.7.8 "collect attribute values of an inheritance stack": base interface first.
        for name in reversed(chain):
            body.append("  if (!%sAddJSONAttributes(ctx, thisVal, result)) {\n    JS_FreeValue(ctx, result);\n"
                        "    return JS_EXCEPTION;\n  }\n" % name)
        body.append("  return result;\n}\n")
        self.extern_json = [n for n in chain if n != self.it.name]
        self.toJSON_body = "".join(body)
        return fn

    # --- legacy platform objects (section 3.9) ---------------------------------------------------------

    def emit_exotic(self):
        if not any(k in self.special for k in ("indexedGetter", "namedGetter")):
            return None
        T = self.c.cls
        name = "LegacyOps"
        parts = ["template <class T>\nstruct %s {\n" % name]
        fields = {}
        ig = self.special.get("indexedGetter")
        if ig:
            m = ig.m
            meth = ig.claim.override(ig.key).get("impl") or (cpp_name(m.name) if m.name else "item")
            r = self.mp.to_js(m.type, "r", self.out)
            # Section 3.9 "supported property indices": [0, length) for interfaces with a length attribute
            # (the getter's null result is then a value), else the indices whose getter result is not null.
            parts.append(
                "  static int indexedGet(JSContext* ctx, ScriptWrappable& o, uint32_t index, JSValue* out) {\n"
                "    T& self = static_cast<T&>(o);\n%s"
                "    decltype(auto) r = self.%s(index);\n%s"
                "    [[maybe_unused]] js::Realm& realm = support::currentRealm(ctx);\n"
                "    *out = %s;\n    return JS_IsException(*out) ? -1 : 1;\n  }\n"
                % ("    if (index >= static_cast<uint32_t>(self.length())) return 0;\n" if self.has_length_attr else "",
                   meth, "" if self.has_length_attr else "    if (support::isNullResult(r)) return 0;\n", r))
            parts.append("  static uint32_t indexedLength(ScriptWrappable& o) {\n")
            if self.has_length_attr:
                parts.append("    return static_cast<uint32_t>(static_cast<T&>(o).length());\n  }\n")
            else:
                parts.append("    (void)o;\n    return 0xFFFFFFFFu;\n  }\n")
            fields["indexedGet"] = "&%s<%s>::indexedGet" % (name, T)
            fields["indexedLength"] = "&%s<%s>::indexedLength" % (name, T)
        isetter = self.special.get("indexedSetter")
        if isetter:
            m = isetter.m
            meth = isetter.claim.override(isetter.key).get("impl") or (cpp_name(m.name) if m.name else "setItem")
            conv = self.mp.converter(m.args[1].type, self.out, "arg")
            parts.append(
                "  static bool indexedSet(JSContext* ctx, ScriptWrappable& o, uint32_t index, JSValueConst value, ExceptionState& es) {\n"
                "    T& self = static_cast<T&>(o);\n    auto v = %s(ctx, value, es);\n    if (es.hadException()) return false;\n"
                "    if constexpr (requires { self.%s(index, v, es); }) self.%s(index, v, es);\n"
                "    else self.%s(index, v);\n    return !es.hadException();\n  }\n" % (conv, meth, meth, meth))
            fields["indexedSet"] = "&%s<%s>::indexedSet" % (name, T)
        ng = self.special.get("namedGetter")
        if ng:
            m = ng.m
            meth = ng.claim.override(ng.key).get("impl") or (cpp_name(m.name) if m.name else "namedItem")
            r = self.mp.to_js(m.type, "r", self.out)
            parts.append(
                "  static int namedGet(JSContext* ctx, ScriptWrappable& o, const AtomicString& name, JSValue* out) {\n"
                "    T& self = static_cast<T&>(o);\n    decltype(auto) r = self.%s(name);\n"
                "    if (support::isNullResult(r)) return 0;\n"
                "    [[maybe_unused]] js::Realm& realm = support::currentRealm(ctx);\n"
                "    *out = %s;\n    return JS_IsException(*out) ? -1 : 1;\n  }\n"
                "  static std::vector<AtomicString> supportedNames(ScriptWrappable& o) {\n"
                "    return support::toAtomicStrings(static_cast<T&>(o).supportedPropertyNames());\n  }\n" % (meth, r))
            fields["namedGet"] = "&%s<%s>::namedGet" % (name, T)
            fields["supportedNames"] = "&%s<%s>::supportedNames" % (name, T)
        nsetter = self.special.get("namedSetter")
        if nsetter:
            m = nsetter.m
            meth = nsetter.claim.override(nsetter.key).get("impl") or (cpp_name(m.name) if m.name else "setNamedItem")
            conv = self.mp.converter(m.args[1].type, self.out, "arg")
            parts.append(
                "  static bool namedSet(JSContext* ctx, ScriptWrappable& o, const AtomicString& name, JSValueConst value, ExceptionState& es) {\n"
                "    T& self = static_cast<T&>(o);\n    auto v = %s(ctx, value, es);\n    if (es.hadException()) return false;\n"
                "    js::CEReactionsScope ceReactions;\n"
                "    if constexpr (requires { self.%s(name, v, es); }) self.%s(name, v, es);\n"
                "    else self.%s(name, v);\n    return !es.hadException();\n  }\n" % (conv, meth, meth, meth))
            fields["namedSet"] = "&%s<%s>::namedSet" % (name, T)
        nd = self.special.get("namedDeleter")
        if nd:
            m = nd.m
            meth = nd.claim.override(nd.key).get("impl") or (cpp_name(m.name) if m.name else "deleteNamedItem")
            parts.append(
                "  static bool namedDelete(JSContext*, ScriptWrappable& o, const AtomicString& name, ExceptionState& es) {\n"
                "    T& self = static_cast<T&>(o);\n    js::CEReactionsScope ceReactions;\n"
                "    if constexpr (requires { { self.%s(name, es) } -> std::convertible_to<bool>; }) return self.%s(name, es);\n"
                "    else if constexpr (requires { { self.%s(name) } -> std::convertible_to<bool>; }) return self.%s(name);\n"
                "    else if constexpr (requires { self.%s(name, es); }) {\n      self.%s(name, es);\n      return !es.hadException();\n    }\n"
                "    else {\n      self.%s(name);\n      return true;\n    }\n  }\n"
                % (meth, meth, meth, meth, meth, meth, meth))
            fields["namedDelete"] = "&%s<%s>::namedDelete" % (name, T)
        parts.append("};\n")
        order = ["indexedGet", "indexedLength", "indexedSet", "namedGet", "supportedNames", "namedSet", "namedDelete"]
        init = ", ".join(fields.get(f, "nullptr") for f in order)
        override = "true" if self.it.ext_attrs.has("LegacyOverrideBuiltIns") else "false"
        unenum = "true" if any(a.ext_attrs.has("LegacyUnenumerableNamedProperties") for a in self.it.ancestors()) else "false"
        parts.append("const js::LegacyPlatformObjectOps kLegacyOps{%s, %s, %s};\n" % (init, override, unenum))
        self.fns.append("".join(parts))
        # Deliberate deviation (WebIDL section 3.9.6, Chrome 156): [[OwnPropertyKeys]] should list indices, then
        # visible names, then own keys; QuickJS appends the exotic get_own_property_names keys after the shape's
        # own keys, so expandos come first. Needs a third_party/quickjs patch (legacy_platform_objects.js skip).
        return "&js::LegacyPlatformExotic<kLegacyOps>::methods"

    # --- callback interfaces with constants (legacy callback interface objects, section 3.12) --------------

    def emit_callback_interface(self, bounds):
        consts = [b for b in bounds if b.m.kind == "const"]
        for b in consts:
            self.emit_const(b)
        self.install_kind = "callback interface"
        n = self.it.name
        body = ["namespace {\n\n"] + self.entries + [
            "JSValue legacyCallbackInterface(JSContext* ctx, JSValueConst, int, JSValueConst*) {\n"
            "  return support::throwIllegalConstructor(ctx);\n}\n\n}  // namespace\n\n",
            "void register%s() {}\n\n" % n,
            "void install%s(js::Realm& realm) {\n" % n,
            "  if (!support::exposedIn(realm, %d, %s)) return;\n" % (self.exposure, "true" if self.secure else "false"),
            "  JSContext* ctx = js::context(realm);\n",
            "  JSValue object = JS_NewCFunction(ctx, legacyCallbackInterface, %s, 0);\n" % cpp_string(n)]
        body += self.iface_installs
        body.append("  support::defineHidden(ctx, js::global(realm), %s, object);\n}\n" % cpp_string(n))
        return self.wrap_file("".join(body))

    def wrap_file(self, body, extra_includes=()):
        inc = ['// GENERATED FILE - DO NOT EDIT. Produced by tools/gen/gen_bindings.py from the IDL of %s\n'
               '// (%s) and %s.\n' % (self.it.name, ", ".join(sorted(self.it.files)), self.c.file),
               '#include <limits>\n#include <optional>\n#include <string>\n#include <utility>\n#include <variant>\n#include <vector>\n\n',
               '#include "bindings/support/support.h"\n', '#include "%s/wrapper_types.h"\n' % self.gen.inc]
        headers = set(self.out.includes)
        if self.c.header:
            headers.add(self.c.header)
        for c in self.gen.m.partials:
            if c.target == self.it.name or c.target in self.it.mixins:
                if c.header and any(x is c for x in self.gen.a.claim_of.values()):
                    headers.add(c.header)
        for h in sorted(headers | set(extra_includes)):
            inc.append('#include "%s"\n' % h)
        for mod in sorted(self.out.modules):
            inc.append('#include "%s/%s/conversions.h"\n' % (self.gen.inc, mod))
        return "".join(inc) + "\nnamespace web::bindings {\n\n" + body + "\n}  // namespace web::bindings\n"

    # --- namespace objects (section 3.13) ---------------------------------------------------------------------

    def finish_namespace(self):
        n = self.it.name
        self.install_kind = "namespace"
        body = []
        if getattr(self, "custom_decls", None):
            body.append("namespace custom {\n%s}  // namespace custom\n\n" % "".join(self.custom_decls))
        body += ["namespace {\n\n", "".join(self.out.helpers), "".join(self.lift_code), "\n".join(self.fns), "\n"]
        body += self.entries
        body.append("\n}  // namespace\n\n")
        body.append("void register%s() {}\n\n" % n)
        T = self.c.cls or "support::NoClass"
        body.append("template <class T>\nvoid installNamespaceMembers(js::Realm& realm, JSValue object) {\n"
                    "  [[maybe_unused]] JSContext* ctx = js::context(realm);\n")
        body += self.iface_installs
        body.append("}\n\n")
        body.append("void install%s(js::Realm& realm) {\n" % n)
        body.append("  if (!support::exposedIn(realm, %d, %s)) return;\n" % (self.exposure, "true" if self.secure else "false"))
        body.append("  JSValue object = support::createNamespaceObject(realm, %s);\n" % cpp_string(n))
        body.append("  installNamespaceMembers<%s>(realm, object);\n" % T)
        body.append("  JS_FreeValue(js::context(realm), object);\n}\n")
        return self.wrap_file("".join(body))

    # --- interfaces ----------------------------------------------------------------------------------------

    def finish_interface(self, groups):
        it = self.it
        n = it.name
        T = self.c.cls
        # Constructor (section 3.7.1.1) and [HTMLConstructor] (HTML section 3.2.3).
        ctor_fn = None
        ctor_len = 0
        ctor_b = getattr(self, "ctor", None)
        if it.ext_attrs.has("HTMLConstructor") or (
                ctor_b is not None and any(x.ext_attrs.has("HTMLConstructor") for x in ctor_b.members)):
            ctor_fn = "htmlConstructor"
            self.fns.append(
                "JSValue htmlConstructor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {\n"
                "  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, %s);\n"
                "  js::BindingCallScope callScope(ctx);\n  js::Realm& realm = support::currentRealm(ctx);\n"
                "  return js::htmlConstructor(ctx, newTarget, support::interfaceObject(realm, &%s), %s);\n}\n"
                % (cpp_string(n), self.info, self.info))
        elif getattr(self, "ctor", None) is not None:
            b = self.ctor
            try:
                ov = b.claim.override("constructor")
                if ov.get("custom"):
                    ctor_fn = self.custom_decl("%s_constructor" % n, "op")
                else:
                    ctor_fn = self.emit_overloads(b, self.uid("construct"), "ctor", n)
                    self._last_has = None
                ctor_len = min(self.required_count(x.args) for x in b.members)
            except Unbindable as e:
                self.gen.block(n, "constructor", str(e), b.claim)
                ctor_fn = None
        if ctor_fn is None and not it.ext_attrs.has("LegacyNoInterfaceObject"):
            ctor_fn = "illegalConstructor"
            self.fns.append("JSValue illegalConstructor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {\n"
                            "  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, %s);\n"
                            "  return support::throwIllegalConstructor(ctx);\n}\n" % cpp_string(n))
        # Legacy factory functions (section 3.7.2).
        factories = []
        for a in it.ext_attrs:
            if a.name != "LegacyFactoryFunction" or not isinstance(a.value, str):
                continue
            fname = a.value
            try:
                fake = Bound([_FactoryMember(a.args or [])], self.c, fname)
                fn = self.emit_overloads(fake, self.uid("factory_" + fname), "factory", fname)
                self._last_has = None
                factories.append((fname, fn, self.required_count(a.args or [])))
            except Unbindable as e:
                self.gen.block(n, fname, str(e), self.c)
        # Stringifier (section 3.7.7): toString on the prototype.
        if getattr(self, "stringifier_attr", None):
            fn = self.uid("toString")
            self.fns.append("JSValue %s(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {\n"
                            "  return %s(ctx, thisVal);\n}\n" % (fn, self.stringifier_attr))
            self.stringifier_fn = fn
        if getattr(self, "stringifier_fn", None):
            e = self.uid("kE_toString")
            self.entries.append("[[maybe_unused]] const JSCFunctionListEntry %s = JS_CFUNC_DEF2(\"toString\", 0, %s, JS_PROP_C_W_E);\n"
                                % (e, self.stringifier_fn))
            (self.unforgeable_installs if self.is_global else self.proto_installs).append(
                "  support::install(ctx, %s, %s);\n" % ("instance" if self.is_global else "proto", e))
        try:
            exotic = self.emit_exotic() if not self.is_global else None
        except Unbindable as e:
            self.gen.block(n, "indexed/named properties", str(e), self.c)
            exotic = None
        # [Default] toJSON support: this interface's JSON attributes.
        json = []
        has_default_json = any(m.kind == "operation" and m.name == "toJSON" and m.ext_attrs.has("Default")
                               for m in it.all_members)
        if has_default_json:
            json.append("bool %sAddJSONAttributes(JSContext* ctx, JSValueConst thisVal, JSValueConst result) {\n" % n)
            for aname, getter in self.json_attrs:
                json.append("  {\n    JSValue v = %s(ctx, thisVal);\n    if (JS_IsException(v)) return false;\n"
                            "    if (JS_IsObject(v) && !JS_IsArray(v) && !JS_IsFunction(ctx, v)) {\n"
                            "      JSValue toJSON = JS_GetPropertyStr(ctx, v, \"toJSON\");\n"
                            "      if (JS_IsFunction(ctx, toJSON)) {\n        JSValue j = JS_Call(ctx, toJSON, v, 0, nullptr);\n"
                            "        JS_FreeValue(ctx, v);\n        v = j;\n      }\n      JS_FreeValue(ctx, toJSON);\n"
                            "      if (JS_IsException(v)) return false;\n    }\n"
                            "    support::addJSONProperty(ctx, result, %s, v);\n  }\n" % (getter, cpp_string(aname)))
            json.append("  return true;\n}\n")
        externs = ["bool %sAddJSONAttributes(JSContext* ctx, JSValueConst thisVal, JSValueConst result);\n" % x
                   for x in getattr(self, "extern_json", [])]

        parent = None
        for anc in it.ancestors()[1:]:
            if anc.name in self.gen.a.exposed:
                parent = anc.name
                break
        is_node = any(a.name == "Node" for a in it.ancestors())
        same_object_total = self.same_object_index
        mask = self.exposure
        body = []
        if has_default_json:
            externs.append("bool %sAddJSONAttributes(JSContext* ctx, JSValueConst thisVal, JSValueConst result);\n" % n)
        body += externs
        if getattr(self, "custom_decls", None):
            body.append("namespace custom {\n%s}  // namespace custom\n\n" % "".join(self.custom_decls))
        body += ["namespace {\n\n", "".join(self.out.helpers), "".join(self.lift_code), "\n"]
        body.append("\n".join(self.fns))
        if getattr(self, "toJSON_body", None):
            body.append(self.toJSON_body)
        body.append("\n")
        body += self.entries
        if self.unscopables:
            names = sorted(set(self.unscopables))
            body.append("const char* const kUnscopables[] = {%s};\n" % ", ".join(cpp_string(x) for x in names))
        body.append("\ntemplate <class T>\nvoid installPrototypeMembers([[maybe_unused]] js::Realm& realm, "
                    "[[maybe_unused]] JSValue proto) {\n  [[maybe_unused]] JSContext* ctx = js::context(realm);\n")
        body += self.proto_installs
        body += self.post_proto
        if self.unscopables:
            body.append("  support::defineUnscopables(ctx, proto, kUnscopables, %d);\n" % len(set(self.unscopables)))
        body.append("}\n\n")
        body.append("void installPrototype(js::Realm& realm, JSValue proto) { installPrototypeMembers<%s>(realm, proto); }\n\n" % T)
        body.append("template <class T>\nvoid installStatics([[maybe_unused]] js::Realm& realm, [[maybe_unused]] JSValue object) {\n"
                    "  [[maybe_unused]] JSContext* ctx = js::context(realm);\n")
        body += self.iface_installs
        body.append("}\n\n")
        body.append("void installInterface(js::Realm& realm, JSValue global) {\n  JSContext* ctx = js::context(realm);\n")
        if it.ext_attrs.has("LegacyNoInterfaceObject"):
            body.append("  (void)global;\n  (void)ctx;\n")
        else:
            body.append("  JSValue object = support::createInterfaceObject(realm, %s, %s, %d, &%s);\n"
                        % (self.info, cpp_string(n), ctor_len, ctor_fn if "<" not in ctor_fn else ctor_fn))
            body.append("  installStatics<%s>(realm, object);\n" % T)
            ns = it.ext_attrs.get("LegacyNamespace")
            if ns is not None:
                body.append("  JSValue nsObject = support::namespaceObject(realm, %s);\n"
                            "  support::defineHidden(ctx, nsObject, %s, JS_DupValue(ctx, object));\n"
                            "  JS_FreeValue(ctx, nsObject);\n" % (cpp_string(ns.value), cpp_string(n)))
            else:
                body.append("  support::defineHidden(ctx, global, %s, JS_DupValue(ctx, object));\n" % cpp_string(n))
            alias = it.ext_attrs.get("LegacyWindowAlias")
            if alias is not None:
                body.append("  if (realm.globalKind() == js::Realm::GlobalKind::Window) {\n")
                for a in alias.values():
                    body.append("    support::defineHidden(ctx, global, %s, JS_DupValue(ctx, object));\n" % cpp_string(a))
                body.append("  }\n")
            body.append("  JS_FreeValue(ctx, object);\n")
        for fname, fn, length in factories:
            body.append("  support::defineHidden(ctx, global, %s, support::createFactoryFunction(realm, %s, %s, %d, &%s));\n"
                        % (cpp_string(fname), self.info, cpp_string(fname), length, fn))
        body.append("}\n\n")
        call = "nullptr"
        if self.c.legacy_caller:
            op = self.op_fns.get(self.c.legacy_caller)
            if op is None:
                self.gen.block(n, "legacyCaller", "operation %s is not bound" % self.c.legacy_caller, self.c)
            else:
                # The platform object's [[Call]] (HTML section 2.6.2.1 for HTMLAllCollection): the operation, with
                # the callee object as this; never a constructor.
                body.append("JSValue legacyCall(JSContext* ctx, JSValueConst funcObj, JSValueConst, int argc, "
                            "JSValueConst* argv, int flags) {\n"
                            "  if (flags & JS_CALL_FLAG_CONSTRUCTOR) return JS_ThrowTypeError(ctx, %s);\n"
                            "  return %s(ctx, funcObj, argc, argv);\n}\n\n"
                            % (cpp_string("%s is not a constructor" % n), op))
                call = "&legacyCall"
        has_unforgeable = bool(self.unforgeable_installs) or self.c.html_dda
        if self.unforgeable_installs:
            body.append("template <class T>\nvoid installUnforgeableMembers([[maybe_unused]] js::Realm& realm, "
                        "[[maybe_unused]] JSValue instance) {\n  [[maybe_unused]] JSContext* ctx = js::context(realm);\n")
            body += self.unforgeable_installs
            body.append("}\n\n")
            if self.is_global:
                # The global gets its members once, at realm creation (WebIDL section 3.7.6 [Global]).
                body.append("void installUnforgeable(js::Realm& realm, JSValue instance) { installUnforgeableMembers<%s>(realm, instance); }\n\n" % T)
            else:
                body.append("const char kUnforgeableKey = 0;\n"
                            "void installUnforgeable(js::Realm& realm, JSValue instance) {\n%s"
                            "  support::installUnforgeableCached(realm, instance, &kUnforgeableKey, &installUnforgeableMembers<%s>);\n}\n\n"
                            % ("  JS_SetIsHTMLDDA(js::context(realm), instance);\n" if self.c.html_dda else "", T))
        elif self.c.html_dda:
            body.append("void installUnforgeable(js::Realm& realm, JSValue instance) { JS_SetIsHTMLDDA(js::context(realm), instance); }\n\n")
        body.append("ScriptWrappable* toNative(void* opaque) { return static_cast<ScriptWrappable*>(opaque); }\n\n")
        body.append("}  // namespace\n\n")
        body.append("".join(json))
        serial = self.serializable_ops()
        body.append(serial[0])
        body.append(
            "extern const js::WrapperTypeInfo %s = {\n"
            "    .interfaceName = %s,\n    .parent = %s,\n    .installPrototype = &installPrototype,\n"
            "    .installInterface = &installInterface,\n    .installUnforgeable = %s,\n    .toNative = &toNative,\n"
            "    .exotic = %s,\n    .call = %s,\n    .exposureMask = %d,\n    .sameObjectSlotCount = %d,\n"
            "    .serializable = %s,\n    .isNode = %s,\n    .isGlobal = %s,\n    .isLegacyPlatformObject = %s,\n"
            "    .isActive = %s,\n};\n\n"
            % (self.info, cpp_string(n), "&k%sWrapperTypeInfo" % parent if parent else "nullptr",
               "&installUnforgeable" if has_unforgeable else "nullptr", exotic or "nullptr", call, mask,
               same_object_total, serial[1], "true" if is_node else "false", "true" if self.is_global else "false",
               "true" if exotic else "false", "true" if self.c.active else "false"))
        body.append("void register%s() {\n  %s::kWrapperTypeKey.info = &%s;\n  js::registerWrapperTypeInfo(%s);\n}\n\n"
                    % (n, T, self.info, self.info))
        if it.ext_attrs.has("CrossOriginIsolated"):
            # [CrossOriginIsolated] (WebIDL section 3.3.9): exposed only when the realm is cross-origin isolated,
            # which this engine never is (js.md section 5).
            body.append("void install%s(js::Realm&) {}\n" % n)
        else:
            body.append("void install%s(js::Realm& realm) {\n  if (!support::exposedIn(realm, %d, %s)) return;\n"
                        "  %s.installInterface(realm, js::global(realm));\n}\n"
                        % (n, mask, "true" if self.secure else "false", self.info))
        return self.wrap_file("".join(body))

    def serializable_ops(self):
        """[Serializable] / [Transferable] (HTML section 2.7; js.md sections 4 and 8): the manifest's
        "serializable" functions, else the class convention `static const js::SerializableOps&
        serializableOps()` (a strict manifest without it is a compile error)."""
        s = self.c.serializable
        if not s:
            if not (self.it.ext_attrs.has("Serializable") or self.it.ext_attrs.has("Transferable")):
                return "", "nullptr"
            T = self.c.cls
            if self.c.strict:
                return ("static_assert(requires { %s::serializableOps(); }, %s);\n\n"
                        % (T, cpp_string("[Serializable] %s: %s has no static serializableOps() (manifest %s)"
                                         % (self.it.name, T, self.c.file))),
                        "&%s::serializableOps()" % T)
            return "", "support::serializableOpsOf<%s>()" % T
        fields = [s.get("serialize", "nullptr"), s.get("deserialize", "nullptr"), s.get("transfer", "nullptr"),
                  s.get("receiveTransfer", "nullptr")]
        code = "const js::SerializableOps k%sSerializableOps{%s};\n\n" % (self.it.name, ", ".join(
            ("&" + f) if f != "nullptr" else f for f in fields))
        return code, "&k%sSerializableOps" % self.it.name


class _FactoryMember:
    """A [LegacyFactoryFunction] signature as an operation-like member (section 3.7.2)."""

    def __init__(self, args):
        from .ast import ExtAttrs
        self.args = args
        self.type = None
        self.kind = "operation"
        self.name = None
        self.static = True
        self.ext_attrs = ExtAttrs()
        self.special = None
        self.stringifier = False


# --- per-module conversions: dictionaries, enumerations, callbacks --------------------------------------

class ConversionsEmitter:
    def __init__(self, gen, module):
        self.gen = gen
        self.model = gen.model
        self.mp = gen.mapper
        self.module = module
        self.out = FileOut()
        self.h_includes = set()

    def emit(self):
        m = self.gen.m
        decls, defs = [], []
        for name in sorted(n for n, mp in m.enums.items() if mp.module == self.module):
            d, c = self.enum(m.enums[name])
            decls.append(d)
            defs.append(c)
        dicts = sorted(n for n, mp in m.dictionaries.items() if mp.module == self.module)
        for name in dicts:
            self.h_includes.add(m.dictionaries[name].header)
            decls.append(self.dictionary_decl(m.dictionaries[name]))
        for name in dicts:
            try:
                defs.append(self.dictionary_def(m.dictionaries[name]))
            except Unbindable as e:
                raise GenError("%s: dictionary %s cannot be converted: %s" % (m.dictionaries[name].file, name, e))
        for name in sorted(n for n, mp in m.callbacks.items() if mp.module == self.module):
            mp = m.callbacks[name]
            self.h_includes.add(mp.header)
            try:
                d, c = self.callback(mp)
            except Unbindable as e:
                if mp.info.get("strict", self._strict(mp)):
                    raise GenError("%s: callback %s cannot be bound: %s" % (mp.file, name, e))
                self.gen.blocked.append((name, "callback", str(e), mp.file))
                continue
            decls.append(d)
            defs.append(c)
        for mp in list(m.enums.values()):
            if mp.module == self.module:
                self.h_includes.add(mp.header)
        hdr = "// GENERATED FILE - DO NOT EDIT. Produced by tools/gen/gen_bindings.py (module %s).\n" % self.module
        h = [hdr, "#pragma once\n\n#include <optional>\n#include <string>\n#include <utility>\n#include <variant>\n"
             "#include <vector>\n\n#include \"bindings/support/support.h\"\n"]
        h += ['#include "%s"\n' % x for x in sorted(self.h_includes)]
        h.append("\nnamespace web::bindings {\n\n")
        h += decls
        h.append("}  // namespace web::bindings\n")
        c = [hdr, '#include "%s/%s/conversions.h"\n\n#include <limits>\n\n' % (self.gen.inc, self.module),
             '#include "%s/wrapper_types.h"\n' % self.gen.inc]
        c += ['#include "%s"\n' % x for x in sorted(self.out.includes - self.h_includes)]
        c += ['#include "%s/%s/conversions.h"\n' % (self.gen.inc, x) for x in sorted(self.out.modules - {self.module})]
        c.append("\nnamespace web::bindings {\n\nnamespace {\n\n")
        c.append("".join(self.out.helpers))
        c.append("\n}  // namespace\n\n")
        c += defs
        c.append("}  // namespace web::bindings\n")
        return "".join(h), "".join(c)

    def _strict(self, mp):
        for claim in self.gen.m.all_claims():
            if claim.file == mp.file:
                return claim.strict
        from .manifest import LENIENT_SEEDS
        return mp.file not in LENIENT_SEEDS

    # --- enumerations (WebIDL section 3.2.22) -----------------------------------------------------------

    def enum(self, mp):
        e = mp.info["enum"]
        values = self.model.enums[mp.name].values
        decl = ("template <>\nstruct EnumTraits<%s> {\n  static JSValue toJS(JSContext* ctx, %s value);\n"
                "  // 1: a value of the enumeration; 0: not one (TypeError recorded when throwOnInvalid); -1: exception.\n"
                "  static int fromJS(JSContext* ctx, JSValueConst v, %s& out, ExceptionState& es, bool throwOnInvalid);\n};\n\n"
                % (e, e, e))
        rows = ", ".join("{%s, %s::%s}" % (cpp_string(v), e, enum_value_name(mp, v)) for v in values)
        cases = "".join("    case %s::%s:\n      return JS_NewString(ctx, %s);\n" % (e, enum_value_name(mp, v), cpp_string(v))
                        for v in values)
        msg = "' is not a valid enum value of type %s." % mp.name
        defs = ("JSValue EnumTraits<%s>::toJS(JSContext* ctx, %s value) {\n  switch (value) {\n%s  }\n"
                "  return JS_NewString(ctx, \"\");\n}\n\n"
                "int EnumTraits<%s>::fromJS(JSContext* ctx, JSValueConst v, %s& out, ExceptionState& es, bool throwOnInvalid) {\n"
                "  // Section 3.2.22: S = ToString(V); a TypeError unless S is one of the enumeration values.\n"
                "  String s = js::toDOMString(ctx, v, es);\n  if (es.hadException()) return -1;\n"
                "  static const struct {\n    const char* name;\n    %s value;\n  } kValues[] = {%s};\n"
                "  for (const auto& entry : kValues) {\n    if (s == entry.name) {\n      out = entry.value;\n      return 1;\n    }\n  }\n"
                "  if (throwOnInvalid) {\n    es.throwTypeError(String(\"The provided value '\") + s + %s);\n    return -1;\n  }\n"
                "  return 0;\n}\n\n" % (e, e, cases, e, e, e, rows, cpp_string(msg)))
        return decl, defs

    # --- dictionaries (section 3.2.17 and js.md section 6 field rules) ----------------------------------

    def dictionary_decl(self, mp):
        s = mp.info["struct"]
        return ("template <>\nstruct DictionaryTraits<%s> {\n"
                "  static bool fromJS(JSContext* ctx, JSValueConst v, %s& out, ExceptionState& es);\n"
                "  // Section 3.2.17 \"IDL dictionary to JavaScript\": the members present, on `object`.\n"
                "  static bool fill(JSContext* ctx, js::Realm& realm, JSValueConst object, const %s& in);\n"
                "  static JSValue toJS(JSContext* ctx, js::Realm& realm, const %s& in);\n};\n\n" % (s, s, s, s))

    def field(self, mp, member):
        f = mp.info.get("fields", {}).get(member.name)
        if isinstance(f, dict):
            return f.get("field", cpp_name(member.name)), f.get("specified")
        if isinstance(f, str):
            return f, None
        return cpp_name(member.name), None

    def segments(self, mp):
        """(mapping or None, dictionary) from the base dictionary: mapped ancestors convert themselves;
        unmapped ones are converted inline into the derived struct (it inherits their fields)."""
        d = self.model.dictionaries[mp.name]
        chain = d.chain()
        out = []
        for anc in chain[:-1]:
            amp = self.gen.m.dictionaries.get(anc.name)
            out.append((amp, anc))
        out.append((mp, d))
        # Only the nearest mapped ancestor is called (it converts its own ancestors).
        last_mapped = None
        for i, (amp, anc) in enumerate(out[:-1]):
            if amp is not None:
                last_mapped = i
        if last_mapped is not None:
            out = [out[last_mapped]] + [x for x in out[last_mapped + 1:]]
        return out, last_mapped is not None

    def dictionary_def(self, mp):
        s = mp.info["struct"]
        segs, has_parent = self.segments(mp)
        lines = ["bool DictionaryTraits<%s>::fromJS(JSContext* ctx, JSValueConst v, %s& out, ExceptionState& es) {\n" % (s, s),
                 "  // Section 3.2.17 step 1: undefined, null or an object.\n"
                 "  if (!JS_IsUndefined(v) && !JS_IsNull(v) && !JS_IsObject(v)) {\n"
                 "    es.throwTypeError(%s);\n    return false;\n  }\n" % cpp_string(
                     "The provided value is not of type '%s'." % mp.name),
                 "  [[maybe_unused]] bool isObject = JS_IsObject(v);\n"]
        fill = ["bool DictionaryTraits<%s>::fill(JSContext* ctx, [[maybe_unused]] js::Realm& realm, "
                "[[maybe_unused]] JSValueConst object, [[maybe_unused]] const %s& in) {\n" % (s, s)]
        first = 0
        if has_parent:
            pmp = segs[0][0]
            ps = pmp.info["struct"]
            self.out.includes.add(pmp.header)
            self.out.modules.add(pmp.module)
            lines.append("  // Step 3: the inherited dictionary's members first.\n"
                         "  if (!DictionaryTraits<%s>::fromJS(ctx, v, out, es)) return false;\n" % ps)
            fill.append("  if (!DictionaryTraits<%s>::fill(ctx, realm, object, in)) return false;\n" % ps)
            first = 1
        for _, d in segs[first:]:
            owner_mp = mp
            for member in sorted(d.members, key=lambda x: x.name):  # step 3.2: lexicographic order
                fname, spec = self.field(owner_mp, member)
                prefix = "Failed to read the '%s' property from '%s': " % (member.name, mp.name)
                conv = self.mp.converter(member.type, self.out, "elem", member.ext_attrs)
                lines.append("  {\n    JSValue value = isObject ? JS_GetPropertyStr(ctx, v, %s) : JS_UNDEFINED;\n"
                             "    if (JS_IsException(value)) {\n      js::capturePendingException(ctx, es);\n      return false;\n    }\n"
                             "    if (!JS_IsUndefined(value)) {\n      auto x = %s(ctx, value, es);\n      JS_FreeValue(ctx, value);\n"
                             "      if (es.hadException()) {\n        support::prefixException(es, %s);\n        return false;\n      }\n"
                             "      support::assign(out.%s, std::move(x));\n%s    }"
                             % (cpp_string(member.name), conv, cpp_string(prefix), fname,
                                "      out.%s = true;\n" % spec if spec else ""))
                if member.default is not None:
                    dexpr = self.mp.default_expr(member.type, member.default, self.out, "elem")
                    if dexpr is None:
                        dexpr = "%s(ctx, JS_UNDEFINED, es)" % conv
                        lines.append(" else {\n      auto x = %s;\n      if (es.hadException()) return false;\n"
                                     "      support::assign(out.%s, std::move(x));\n    }\n  }\n" % (dexpr, fname))
                    else:
                        lines.append(" else {\n      support::assign(out.%s, %s);\n    }\n  }\n" % (fname, dexpr))
                elif member.required:
                    lines.append(" else {\n      es.throwTypeError(%s);\n      return false;\n    }\n  }\n"
                                 % cpp_string(prefix + "Required member is undefined."))
                else:
                    lines.append("\n  }\n")
                # toJS: the members present (section 3.2.17, IDL to ES, step 3.2).
                always = member.default is not None or member.required
                if not spec and always and self.model.resolve(member.type).nullable:
                    # A nullable member with a default (or required) is always present; its field's empty
                    # state is the IDL null value.
                    to_js = self.mp.to_js(member.type, "in.%s" % fname, self.out, "realm")
                    present = "true"
                else:
                    to_js = self.mp.to_js(member.type, "support::fieldValue(in.%s)" % fname, self.out, "realm")
                    present = "in.%s" % spec if spec else "support::present(in.%s, %s)" % (
                        fname, "true" if always else "false")
                fill.append("  if (%s) {\n    JSValue x = %s;\n    if (JS_IsException(x)) return false;\n"
                            "    JS_DefinePropertyValueStr(ctx, object, %s, x, JS_PROP_C_W_E);\n  }\n"
                            % (present, to_js, cpp_string(member.name)))
        lines.append("  return true;\n}\n\n")
        fill.append("  return true;\n}\n\n")
        to_js = ("JSValue DictionaryTraits<%s>::toJS(JSContext* ctx, js::Realm& realm, const %s& in) {\n"
                 "  JSValue object = JS_NewObject(ctx);\n  if (!fill(ctx, realm, object, in)) {\n"
                 "    JS_FreeValue(ctx, object);\n    return JS_EXCEPTION;\n  }\n  return object;\n}\n\n" % (s, s))
        return "".join(lines) + "".join(fill) + to_js

    # --- callbacks (WebIDL sections 3.11-3.12; js.md section 5 "Callbacks") ------------------------------

    def callback(self, mp):
        name = mp.name
        cls = mp.info["class"]
        is_iface = name not in self.model.callbacks
        if is_iface:
            it = self.model.interfaces[name]
            ops = [m for m in it.members if m.kind == "operation" and m.name]
            if len(ops) != 1:
                raise Unbindable("callback interface %s needs exactly one operation" % name)
            op = ops[0]
            args, ret, op_name = op.args, op.type, op.name
        else:
            cb = self.model.callbacks[name]
            args, ret, op_name = cb.args, cb.type, None
        method = mp.info.get("method") or (op_name if is_iface else "call")
        params, conv_args, decl_params = [], [], []
        variadic = None
        for i, a in enumerate(args):
            pname = "p%d" % i
            if a.variadic:
                ptype = "const std::vector<%s>&" % self.mp.cpp(a.type, self.out)
                variadic = (pname, a.type)
            else:
                ptype = self.mp.callback_param(a.type, self.out)
            params.append("%s %s" % (ptype, pname))
            decl_params.append(ptype)
            if not a.variadic:
                conv_args.append(self.mp.to_js(a.type, pname, self.out, "realm"))
        void = ret is None or self.mp.category(ret) == "undefined"
        rtype = "void" if void else self.mp.cpp(ret, self.out)
        cname = "JS" + name
        p = ", ".join(params)
        pes = ", ".join(params + ["ExceptionState& es"])
        names = ", ".join("p%d" % i for i in range(len(args)))
        decl = ("// A JS-backed %s (WebIDL section %s); the owner of the C++ object reports it through traceJS.\n"
                "class %s final : public %s, public js::CallbackBase {\n public:\n"
                "  static RefPtr<%s> create(js::Realm& realm, JSContext* ctx, JSValueConst callable) {\n"
                "    return adoptRef(new %s(realm, ctx, callable));\n  }\n"
                "  // Exceptions are reported (HTML section 8.1.4.6 \"report the exception\").\n"
                "  %s %s(%s);\n"
                "  // Exceptions stay pending (ExceptionState::Kind::JSException) for C++ callers that rethrow.\n"
                "  %s %s(%s);\n"
                "  void traceJS(JSTracer& tracer) const { traceCallback(tracer); }\n\n private:\n"
                "  %s(js::Realm& realm, JSContext* ctx, JSValueConst callable)\n"
                "      : js::CallbackBase(realm, ctx, callable, %s) {}\n"
                "  %s invokeWith(%s, js::CallbackBase::OnException mode);\n};\n\n"
                % ("callback interface" if is_iface else "callback function", "3.12" if is_iface else "3.11",
                   cname, cls, cname, cname, rtype, method, p, rtype, method, pes, cname,
                   "true" if is_iface else "false", rtype, pes))
        argc = len(conv_args)
        body = ["%s %s::invokeWith(%s, js::CallbackBase::OnException mode) {\n" % (rtype, cname, pes),
                "  js::Realm* callbackRealm = this->callbackRealm();\n",
                "  if (!callbackRealm) return%s;\n" % ("" if void else " %s{}" % rtype),
                "  js::Realm& realm = *callbackRealm;\n  JSContext* ctx = js::context(realm);\n",
                "  std::vector<JSValue> argv;\n"]
        for e in conv_args:
            body.append("  argv.push_back(%s);\n" % e)
        if variadic:
            body.append("  for (const auto& e : %s) argv.push_back(%s);\n"
                        % (variadic[0], self.mp.to_js(variadic[1], "e", self.out, "realm")))
        body.append("  JSValue result = invoke(JS_UNDEFINED, static_cast<int>(argv.size()), argv.data(), %s, es, mode);\n"
                    % (cpp_string(op_name) if is_iface else "nullptr"))
        body.append("  for (JSValue v : argv) JS_FreeValue(ctx, v);\n")
        if void:
            body.append("  JS_FreeValue(ctx, result);\n}\n\n")
        else:
            conv = self.mp.converter(ret, self.out, "elem")
            body.append("  if (JS_IsException(result)) return %s{};\n  ExceptionState conversion;\n"
                        "  %s r = %s(ctx, result, conversion);\n  JS_FreeValue(ctx, result);\n"
                        "  if (conversion.hadException()) {\n"
                        "    if (mode == js::CallbackBase::OnException::Rethrow) {\n      js::throwException(ctx, conversion);\n"
                        "      es.rethrowJSException();\n    } else {\n      js::throwException(ctx, conversion);\n"
                        "      js::reportPendingException(ctx);\n    }\n    return %s{};\n  }\n  return r;\n}\n\n"
                        % (rtype, rtype, conv, rtype))
        body.append("%s %s::%s(%s) {\n  ExceptionState es;\n  %sinvokeWith(%s, js::CallbackBase::OnException::Report);\n}\n\n"
                    % (rtype, cname, method, p, "" if void else "return ", ", ".join(([names] if names else []) + ["es"])))
        body.append("%s %s::%s(%s) {\n  %sinvokeWith(%s, js::CallbackBase::OnException::Rethrow);\n}\n\n"
                    % (rtype, cname, method, pes, "" if void else "return ", ", ".join(([names] if names else []) + ["es"])))
        return decl, "".join(body)
