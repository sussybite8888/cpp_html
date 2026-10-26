"""IDL type -> C++ type, JS -> C++ conversion functions and C++ -> JS result expressions.

Conversions follow WebIDL section 3.2 "JavaScript type mapping"; the C++ representations follow
docs/design/js.md sections 5-6:

  element form (dictionary fields, sequence elements, union alternatives, callback results)
    boolean bool; byte..unsigned long long int8_t..uint64_t; float/double float/double;
    DOMString/USVString String; ByteString std::string; any/object/symbol/bigint js::ScriptValue;
    interface RefPtr<C>; dictionary S; enum E; callback RefPtr<C>; sequence<T>/FrozenArray<T> std::vector;
    record<K, V> std::vector<std::pair<String, V>>; Promise<T> RefPtr<Promise>; union std::variant;
    buffer source Bytes (bufferMode copy/transfer) or js::ArrayBufferViewRef (inPlace);
    T? std::optional<T> (pointer-like and script-value types use their own null).
  argument form: as above, except interfaces are support::Ref<C> (non-null) / support::Ptr<C>
    (nullable or optional) and nullable or optional strings are support::OptString, which bind to the
    parameter forms modules use (T&, T*, RefPtr<T>; const String&, AtomicString, std::optional<String>);
    optional arguments without a default are std::optional<T>.
"""

from .ast import ExtAttrs, Type
from .parser import BUFFER_TYPES

INTEGERS = {
    "byte": ("int8_t", "toByte"), "octet": ("uint8_t", "toOctet"), "short": ("int16_t", "toShort"),
    "unsigned short": ("uint16_t", "toUnsignedShort"), "long": ("int32_t", "toLong"),
    "unsigned long": ("uint32_t", "toUnsignedLong"), "long long": ("int64_t", "toLongLong"),
    "unsigned long long": ("uint64_t", "toUnsignedLongLong"),
}
FLOATS = {"float": ("float", True), "unrestricted float": ("float", False), "double": ("double", True),
          "unrestricted double": ("double", False)}
STRINGS = {"DOMString", "USVString", "ByteString"}
# JSTypedArrayEnum (quickjs.h) of each typed array type.
TYPED_ARRAYS = {"Uint8ClampedArray": 0, "Int8Array": 1, "Uint8Array": 2, "Int16Array": 3, "Uint16Array": 4,
                "Int32Array": 5, "Uint32Array": 6, "BigInt64Array": 7, "BigUint64Array": 8, "Float16Array": 9,
                "Float32Array": 10, "Float64Array": 11}
# WebIDL section 2.13.33 buffer source typedefs, built in when the IDL set does not define them.
BUFFER_TYPEDEFS = {"ArrayBufferView", "BufferSource", "AllowSharedBufferSource"}
EVENT_HANDLER_TYPES = {"EventHandler": "Normal", "OnErrorEventHandler": "OnError",
                       "OnBeforeUnloadEventHandler": "OnBeforeUnload"}


class Unbindable(Exception):
    """A member cannot be bound because a type it uses has no C++ mapping."""


def cpp_string(s):
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch in '"\\':
            out.append("\\" + ch)
        elif 32 <= o < 127:
            out.append(ch)
        else:
            out.append("\\u%04x" % o if o < 0x10000 else "\\U%08x" % o)
    out.append('"')
    return "".join(out)


def cpp_u16(s):
    return "u" + cpp_string(s)


def ident(s):
    return "".join(c if c.isalnum() else "_" for c in s)


class FileOut:
    """What one generated .cpp needs: includes, converter functions, modules and wrapper types."""

    def __init__(self):
        self.includes = set()
        self.modules = set()       # modules whose conversions.h is needed
        self.helpers = []          # code of converter functions, in dependency order
        self.helper_names = {}     # key -> name
        self.uses_dictionary_to_js = set()


class Mapper:
    def __init__(self, model, manifests, gen):
        self.model = model
        self.m = manifests
        self.gen = gen  # emit.Generator: knows exposed interfaces, include prefix

    # --- classification ------------------------------------------------------------------------------

    def resolve(self, t):
        return self.model.resolve(t)

    def category(self, t):
        t = self.resolve(t)
        if t.union is not None:
            members, _ = self.model.flattened_union(t)
            if members and all(self.category(u) == "buffer" for u in members):
                return "buffer"
            return "union"
        if t.generic:
            return {"sequence": "sequence", "FrozenArray": "frozen", "ObservableArray": "sequence", "record": "record",
                    "Promise": "promise", "async_sequence": "async_sequence"}[t.generic]
        n = t.name
        if n in ("any", "undefined", "object", "symbol", "bigint", "boolean"):
            return n
        if n in INTEGERS:
            return "integer"
        if n in FLOATS:
            return "float"
        if n in STRINGS:
            return "string"
        if n in BUFFER_TYPES or (n in BUFFER_TYPEDEFS and n not in self.model.typedefs):
            return "buffer"
        k = self.model.kind_of(n)
        if k in ("interface", "namespace"):
            return "interface"
        if k == "callback interface":
            return "callback interface"
        if k in ("dictionary", "enum", "callback"):
            return k
        raise Unbindable("unknown type %s" % n)

    def is_numeric(self, t):
        return self.category(t) in ("integer", "float")

    def buffer_kinds(self, t):
        """(BufferKind mask, typed array type or -1, display name) of a buffer source type."""
        t = self.resolve(t)
        names = [u.name for u in self.model.flattened_union(t)[0]] if t.union is not None else [t.name]
        mask, ta = 0, -1
        for n in names:
            if n in ("ArrayBuffer", "SharedArrayBuffer"):
                mask |= 1
            elif n == "DataView":
                mask |= 2
            elif n == "ArrayBufferView":
                mask |= 6
            elif n in ("BufferSource", "AllowSharedBufferSource"):
                mask |= 7
            elif n in TYPED_ARRAYS:
                mask |= 4
                ta = TYPED_ARRAYS[n] if len(names) == 1 else -1
        return mask, ta, " or ".join(names)

    # --- C++ types -------------------------------------------------------------------------------------

    def iface_class(self, name):
        if name == "WindowProxy":
            name = "Window"
        c = self.m.interfaces.get(name)
        if c is not None and c.cls:
            return c.cls
        g = self.m.globals.get(name)
        if g is not None:
            return g.info["class"]
        raise Unbindable("interface %s has no manifest" % name)

    def iface_info(self, name, out):
        if name == "WindowProxy":
            name = "Window"
        self.iface_class(name)
        if name not in self.m.interfaces:
            raise Unbindable("interface %s has no manifest" % name)
        hdr = self.m.interfaces[name].header
        if hdr:
            out.includes.add(hdr)
        return "&k%sWrapperTypeInfo" % name

    def mapping(self, table, name, what, out):
        mp = table.get(name)
        if mp is None:
            raise Unbindable("%s %s has no manifest mapping" % (what, name))
        out.includes.add(mp.header)
        out.modules.add(mp.module)
        return mp

    def cpp(self, t, out, mode="copy"):
        """The element form C++ type of `t`."""
        t = self.resolve(t)
        cat = self.category(t)
        base = self._cpp_base(t, cat, out, mode)
        if t.nullable and cat not in ("any", "object", "interface", "callback", "callback interface", "promise",
                                      "async_sequence", "symbol", "bigint"):
            return "std::optional<%s>" % base
        if cat == "union" and not t.nullable:
            _, inner_nullable = self.model.flattened_union(t)
            if inner_nullable:
                return "std::optional<%s>" % base
        return base

    def _cpp_base(self, t, cat, out, mode):
        if cat in ("any", "object", "symbol", "bigint", "async_sequence"):
            return "js::ScriptValue"
        if cat == "undefined":
            return "std::monostate"
        if cat == "boolean":
            return "bool"
        if cat == "integer":
            return INTEGERS[t.name][0]
        if cat == "float":
            return FLOATS[t.name][0]
        if cat == "string":
            return "std::string" if t.name == "ByteString" else "String"
        if cat == "buffer":
            return "js::ArrayBufferViewRef" if mode == "inPlace" else "Bytes"
        if cat == "interface":
            return "RefPtr<%s>" % self.iface_class(t.name)
        if cat == "dictionary":
            return self.mapping(self.m.dictionaries, t.name, "dictionary", out).info["struct"]
        if cat == "enum":
            return self.mapping(self.m.enums, t.name, "enum", out).info["enum"]
        if cat in ("callback", "callback interface"):
            return "RefPtr<%s>" % self.mapping(self.m.callbacks, t.name, "callback", out).info["class"]
        if cat in ("sequence", "frozen"):
            return "std::vector<%s>" % self.cpp(t.args[0], out, mode)
        if cat == "record":
            return "std::vector<std::pair<String, %s>>" % self.cpp(t.args[1], out, mode)
        if cat == "promise":
            return "RefPtr<Promise>"
        if cat == "union":
            members, _ = self.model.flattened_union(t)
            alts = []
            if any(self.category(u) == "undefined" for u in members):
                alts.append("std::monostate")
            for u in members:
                if self.category(u) != "undefined":
                    c = self.cpp(u, out, mode)
                    if c not in alts:
                        alts.append(c)
            return "std::variant<%s>" % ", ".join(alts)
        raise Unbindable("no C++ type for %s" % t)

    def arg_cpp(self, t, optional_without_default, out, mode="copy"):
        t = self.resolve(t)
        cat = self.category(t)
        if cat == "interface":
            cls = self.iface_class(t.name)
            return ("support::Ptr<%s>" if (t.nullable or optional_without_default) else "support::Ref<%s>") % cls
        if cat == "string" and t.name != "ByteString" and (t.nullable or optional_without_default):
            return "support::OptString"
        c = self.cpp(t, out, mode)
        if optional_without_default and not c.startswith("std::optional<") and cat not in (
                "any", "callback", "callback interface", "dictionary", "promise", "object", "symbol", "bigint"):
            return "std::optional<%s>" % c
        return c

    # --- JS -> C++ converter functions ------------------------------------------------------------------

    def converter(self, t, out, repr_="elem", ext=None, mode="copy", setter=False):
        """Name of `static <C++ type> convN(JSContext*, JSValueConst, ExceptionState&)` converting to `t`."""
        t = self.resolve(t)
        ext = ExtAttrs(list(ext or []) + list(t.ext_attrs))
        flags = tuple(sorted(a.name for a in ext if a.name in ("EnforceRange", "Clamp", "LegacyNullToEmptyString",
                                                               "AllowShared", "LegacyTreatNonObjectAsNull")))
        key = (str(t), repr_, flags, mode, setter)
        if key in out.helper_names:
            return out.helper_names[key]
        cat = self.category(t)
        ret_type = self.arg_cpp(t, False, out, mode) if repr_ == "arg" else self.cpp(t, out, mode)
        body = self._converter_body(t, cat, ret_type, out, repr_, ext, mode)
        name = "conv%d" % len(out.helpers)
        out.helper_names[key] = name
        out.helpers.append("[[maybe_unused]] %s %s(JSContext* ctx, JSValueConst v, ExceptionState& es) {\n%s}\n"
                           % (ret_type, name, body))
        return name

    def _null_prefix(self, t, cat, ret_type):
        if t.nullable and cat not in ("any",):
            null = {"object": "js::ScriptValue::null()", "symbol": "js::ScriptValue::null()",
                    "bigint": "js::ScriptValue::null()"}.get(cat, "%s()" % ret_type)
            if ret_type.startswith("std::optional<"):
                null = "std::nullopt"
            return "  if (JS_IsNull(v) || JS_IsUndefined(v)) return %s;\n" % null
        return ""

    def _converter_body(self, t, cat, ret_type, out, repr_, ext, mode):
        pre = self._null_prefix(t, cat, ret_type)
        conversion = "Clamp" if ext.has("Clamp") else "EnforceRange" if ext.has("EnforceRange") else "Normal"
        if cat == "boolean":
            return pre + "  return js::toBoolean(ctx, v, es);\n"
        if cat == "integer":
            return pre + "  return js::%s(ctx, v, js::IntegerConversion::%s, es);\n" % (INTEGERS[t.name][1], conversion)
        if cat == "float":
            cpp, restricted = FLOATS[t.name]
            fn = "toFloat" if cpp == "float" else "toDouble"
            return pre + "  return js::%s(ctx, v, %s, es);\n" % (fn, "true" if restricted else "false")
        if cat == "string":
            if t.name == "ByteString":
                return pre + "  return js::toByteString(ctx, v, es);\n"
            if t.name == "USVString":
                expr = "js::toUSVString(ctx, v, es)"
            else:
                nh = "LegacyNullToEmptyString" if ext.has("LegacyNullToEmptyString") else "Default"
                expr = "js::toDOMString(ctx, v, es, js::NullHandling::%s)" % nh
            if ret_type == "support::OptString":
                return pre + "  return support::OptString(%s);\n" % expr
            return pre + "  return %s;\n" % expr
        if cat == "any":
            return "  (void)es;\n  return js::toScriptValue(ctx, v);\n"
        if cat in ("object", "symbol", "bigint"):
            fn = {"object": "toObject", "symbol": "toSymbol", "bigint": "toBigInt"}[cat]
            return pre + "  return support::%s(ctx, v, es);\n" % fn
        if cat == "async_sequence":
            return pre + "  return support::toObject(ctx, v, es);\n"
        if cat == "interface":
            cls = self.iface_class(t.name)
            info = self.iface_info(t.name, out)
            name = t.name if t.name != "WindowProxy" else "Window"
            if ret_type.startswith("support::Ref<"):
                fn = "toRef"
            elif ret_type.startswith("support::Ptr<"):
                fn = "toPtr"
            else:
                fn = "toRefPtr"
            return "  return support::%s<%s>(ctx, v, %s, %s, es);\n" % (fn, cls, info, cpp_string(name))
        if cat == "dictionary":
            s = self.cpp(t, out)
            return ("  %s out{};\n  DictionaryTraits<%s>::fromJS(ctx, v, out, es);\n  return out;\n" % (s, s))
        if cat == "enum":
            e = self.mapping(self.m.enums, t.name, "enum", out).info["enum"]
            body = "  %s out{};\n  EnumTraits<%s>::fromJS(ctx, v, out, es, true);\n" % (e, e)
            if ret_type.startswith("std::optional<"):
                return pre + body + "  if (es.hadException()) return std::nullopt;\n  return out;\n"
            return pre + body + "  return out;\n"
        if cat in ("callback", "callback interface"):
            mp = self.mapping(self.m.callbacks, t.name, "callback", out)
            js_class = "JS" + t.name
            if cat == "callback":
                treat = "true" if ext.has("LegacyTreatNonObjectAsNull") or self._treat_non_object(t) else "false"
                check = "support::checkCallable(ctx, v, %s, es)" % treat
            else:
                check = "support::checkCallbackInterface(ctx, v, es)"
            return (pre + "  if (!%s) return nullptr;\n"
                    "  return %s::create(support::currentRealm(ctx), ctx, v);\n" % (check, js_class))
        if cat in ("sequence", "frozen"):
            elem = self.cpp(t.args[0], out, mode)
            fn = self.converter(t.args[0], out, "elem", mode=mode)
            if ret_type.startswith("std::optional<"):
                return pre + "  auto r = js::toSequence<%s>(ctx, v, &%s, es);\n  return r;\n" % (elem, fn)
            return pre + "  return js::toSequence<%s>(ctx, v, &%s, es);\n" % (elem, fn)
        if cat == "record":
            elem = self.cpp(t.args[1], out, mode)
            fn = self.converter(t.args[1], out, "elem", mode=mode)
            key = t.args[0].name
            body = pre + "  auto r = js::toRecord<%s>(ctx, v, &%s, es);\n" % (elem, fn)
            if key == "USVString":  # WebIDL section 3.2.19 step 4.2.2: keys converted with the key type
                body += "  for (auto& e : r) e.first = e.first.toWellFormed();\n"
            elif key == "ByteString":
                body += ("  for (auto& e : r) {\n    for (char16_t c : e.first.view()) {\n      if (c > 0xFF) {\n"
                         "        es.throwTypeError(\"Value is not a valid ByteString.\");\n        return {};\n"
                         "      }\n    }\n  }\n")
            return body + "  return r;\n"
        if cat == "promise":
            return "  return support::toPromise(ctx, v, es);\n"
        if cat == "buffer":
            mask, ta, name = self.buffer_kinds(t)
            if mode == "inPlace":
                expr = "support::toBufferRef(ctx, v, %d, %d, %s, es)" % (mask, ta, cpp_string(name))
            elif mode == "transfer":
                expr = "support::transferBuffer(ctx, v, es)"
            else:
                expr = "support::toBufferBytes(ctx, v, %d, %d, %s, es)" % (mask, ta, cpp_string(name))
            return pre + "  return %s;\n" % expr
        if cat == "union":
            return self._union_body(t, ret_type, out, mode)
        raise Unbindable("cannot convert %s" % t)

    def _treat_non_object(self, t):
        cb = self.model.callbacks.get(t.name)
        return cb is not None and cb.ext_attrs.has("LegacyTreatNonObjectAsNull")

    def _union_body(self, t, ret_type, out, mode):
        """WebIDL section 3.2.24 "ECMAScript value to IDL union type"."""
        members, nullable = self.model.flattened_union(t)
        nullable = nullable or t.nullable
        cats = [(u, self.category(u)) for u in members]
        variant = ret_type[len("std::optional<"):-1] if ret_type.startswith("std::optional<") else ret_type

        def alt(u, value="v"):
            fn = self.converter(u, out, "elem", mode=mode)
            return ("    auto r = %s(ctx, %s, es);\n    if (es.hadException()) return {};\n"
                    "    return %s(std::move(r));\n" % (fn, value, variant))

        def first(*kinds):
            for u, c in cats:
                if c in kinds:
                    return u
            return None

        lines = []
        if first("undefined") is not None:  # step 1
            lines.append("  if (JS_IsUndefined(v)) return %s(std::monostate());\n" % variant)
        if nullable:  # step 2
            lines.append("  if (JS_IsNull(v) || JS_IsUndefined(v)) return std::nullopt;\n")
        d = first("dictionary")
        if d is not None:  # step 3
            lines.append("  if (JS_IsNull(v) || JS_IsUndefined(v)) {\n%s  }\n" % alt(d))
        ifaces = [u for u, c in cats if c == "interface"]
        if ifaces or first("object") is not None:  # step 4: platform objects
            body = ""
            for u in ifaces:
                body += "    if (support::implementsInterface(ctx, v, %s)) {\n%s    }\n" % (self.iface_info(u.name, out), alt(u))
            if first("object") is not None:
                body += "    if (support::isPlatformObject(v)) {\n%s    }\n" % alt(first("object"))
            lines.append("  if (JS_IsObject(v)) {\n%s  }\n" % body)
        for u, c in cats:  # steps 5-7: buffer source types
            if c == "buffer":
                mask, ta, _ = self.buffer_kinds(u)
                lines.append("  if (support::isBufferSource(v, %d, %d)) {\n%s  }\n" % (mask, ta, alt(u)))
        cb = first("callback")
        if cb is not None:  # step 8
            lines.append("  if (JS_IsFunction(ctx, v)) {\n%s  }\n" % alt(cb))
        seq = first("sequence", "frozen")
        objlike = first("dictionary", "record", "callback interface")
        obj = first("object")
        if seq is not None or objlike is not None or obj is not None:  # step 9
            body = ""
            if seq is not None:
                body += ("    int hasIterator = support::hasIteratorMethod(ctx, v, es);\n"
                         "    if (hasIterator < 0) return {};\n    if (hasIterator > 0) {\n%s    }\n" % alt(seq))
            if objlike is not None:
                body += "    {\n%s    }\n" % alt(objlike)
            elif obj is not None:
                body += "    {\n%s    }\n" % alt(obj)
            lines.append("  if (JS_IsObject(v)) {\n%s  }\n" % body)
        b = first("boolean")
        if b is not None:  # step 10
            lines.append("  if (JS_IsBool(v)) {\n%s  }\n" % alt(b))
        num = first("integer", "float")
        if num is not None:  # step 11
            lines.append("  if (JS_IsNumber(v)) {\n%s  }\n" % alt(num))
        big = first("bigint")
        if big is not None:  # step 12
            lines.append("  if (JS_IsBigInt(v)) {\n%s  }\n" % alt(big))
        s = first("string")
        enum = first("enum")
        for fallback in (s, enum, num, b, big):  # steps 13-16
            if fallback is not None:
                lines.append("  {\n%s  }\n" % alt(fallback))
                break
        else:
            names = " or ".join(str(u) for u in members)
            lines.append("  es.throwTypeError(String::fromUtf8(%s));\n  return {};\n"
                         % cpp_string("The provided value is not of type '(%s)'." % names))
        return "".join(lines)

    # --- C++ -> JS result expressions ----------------------------------------------------------------------

    def to_js(self, t, expr, out, realm="realm"):
        """A C++ expression converting the C++ value `expr` (an lvalue) to a new JSValue."""
        t = self.resolve(t)
        cat = self.category(t)
        nullable = t.nullable
        if cat == "undefined":
            return "JS_UNDEFINED"
        if cat == "boolean" or cat in ("integer", "float"):
            if nullable:
                return "support::numberOrNullToJS(ctx, %s)" % expr
            return "support::numberToJS(ctx, %s)" % expr
        if cat == "string":
            return "support::stringToJS(ctx, %s, %s, %s)" % (expr, "true" if nullable else "false",
                                                             "true" if t.name == "ByteString" else "false")
        if cat == "interface":
            # An interface without a manifest is not exposed (js.md section 6), so a result of that type cannot
            # be bound either; the manifest also supplies the header that completes the C++ type.
            self.iface_info(t.name, out)
            return "support::wrappableToJS(%s, %s)" % (realm, expr)
        if cat == "dictionary":
            mp = self.mapping(self.m.dictionaries, t.name, "dictionary", out)
            out.uses_dictionary_to_js.add(t.name)
            self.gen.dictionaries_to_js.add(t.name)
            return "support::dictionaryToJS(ctx, %s, %s)" % (realm, expr)
        if cat == "enum":
            self.mapping(self.m.enums, t.name, "enum", out)
            return "support::enumToJS(ctx, %s)" % expr
        if cat in ("any", "object", "symbol", "bigint", "async_sequence"):
            return "support::valueToJS(ctx, %s, %s)" % (realm, expr)
        if cat in ("callback", "callback interface"):
            return "support::callbackToJS(ctx, %s)" % expr
        if cat in ("sequence", "frozen"):
            inner = self.to_js(t.args[0], "e", out, realm)
            return ("support::sequenceToJS(ctx, %s, [&](const auto& e) -> JSValue { return %s; }, %s)"
                    % (expr, inner, "true" if cat == "frozen" else "false"))
        if cat == "record":
            inner = self.to_js(t.args[1], "e", out, realm)
            return "support::recordToJS(ctx, %s, [&](const auto& e) -> JSValue { return %s; })" % (expr, inner)
        if cat == "promise":
            return "support::promiseToJS(%s, %s)" % (realm, expr)
        if cat in ("union", "buffer"):
            for u in (self.model.flattened_union(t)[0] if t.union is not None else []):
                c = self.category(u)
                if c == "dictionary":
                    self.gen.dictionaries_to_js.add(u.name)
                    self.mapping(self.m.dictionaries, u.name, "dictionary", out)
                elif c == "enum":
                    self.mapping(self.m.enums, u.name, "enum", out)
                elif c == "interface":
                    self.iface_class(u.name)
            if cat == "buffer":
                return "support::bufferToJS(ctx, %s, %s)" % (expr, cpp_string(self.buffer_kinds(t)[2].split(" ")[0]))
            return "support::valueToJS(ctx, %s, %s)" % (realm, expr)
        raise Unbindable("cannot return %s" % t)

    # --- C++ -> JS for callback arguments ------------------------------------------------------------------

    def callback_param(self, t, out):
        """The C++ parameter type of a callback method argument (the module calls the callback)."""
        t = self.resolve(t)
        cat = self.category(t)
        if cat == "interface":
            cls = self.iface_class(t.name)
            return ("%s*" if t.nullable else "%s&") % cls
        if cat in ("boolean", "integer", "float", "enum") and not t.nullable:
            return self.cpp(t, out)
        return "const %s&" % self.cpp(t, out)

    # --- defaults (WebIDL section 2.5.3 "default values") -------------------------------------------------

    def default_expr(self, t, default, out, repr_="arg"):
        t = self.resolve(t)
        cat = self.category(t)
        ctype = self.arg_cpp(t, False, out) if repr_ == "arg" else self.cpp(t, out)
        k = default.kind
        if k == "null":
            if ctype.startswith("std::optional<"):
                return "std::nullopt"
            if cat in ("object", "any"):
                return "js::ScriptValue::null()"
            return "%s()" % ctype
        if k == "undefined":
            return "js::ScriptValue::undefined()" if cat == "any" else "%s()" % ctype
        if k == "bool":
            return "true" if default.value else "false"
        if k in ("int", "float"):
            v = default.value
            if isinstance(v, float):
                if v != v:
                    return "std::numeric_limits<double>::quiet_NaN()"
                if v in (float("inf"), float("-inf")):
                    return ("-" if v < 0 else "") + "std::numeric_limits<double>::infinity()"
                return repr(v)
            if cat == "float":
                return "%d.0" % v
            if v < -(1 << 31) or v > (1 << 31) - 1:
                return "%s(%dLL)" % (INTEGERS.get(t.name, ("int64_t",))[0], v) if v >= -(1 << 63) else str(v)
            return str(v)
        if k == "string":
            if cat == "enum":
                mp = self.mapping(self.m.enums, t.name, "enum", out)
                return "%s::%s" % (mp.info["enum"], enum_value_name(mp, default.value))
            if cat == "union":
                return "%s(String(%s))" % (ctype, cpp_u16(default.value))
            if ctype == "std::string":
                return "std::string(%s)" % cpp_string(default.value)
            if ctype == "support::OptString":
                return "support::OptString(String(%s))" % cpp_u16(default.value)
            return "String(%s)" % cpp_u16(default.value)
        if k == "sequence":
            return "%s()" % ctype
        if k == "dictionary":
            return None  # converted from undefined (applies member defaults)
        raise Unbindable("unsupported default %r" % default)


def enum_value_name(mapping, value):
    v = mapping.info.get("values", {}).get(value)
    if v:
        return v
    from_parts = "".join(p[:1].upper() + p[1:] for p in value.replace("_", "-").replace(" ", "-").replace("/", "-")
                         .replace(".", "-").replace("+", "-").split("-") if p)
    out = "".join(c for c in from_parts if c.isalnum())
    if not out:
        return "Empty"
    if out[0].isdigit():
        out = "N" + out
    return out
