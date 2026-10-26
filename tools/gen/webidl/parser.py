"""WebIDL tokenizer and recursive-descent parser.

Follows the WebIDL Living Standard grammar (appendix "IDL grammar"; section 2 for semantics). Each
production below names the grammar rule it implements. Every error raises IDLError with the file and
line, never a Python exception of another type, so a corrupt or truncated file is a clean diagnostic.
"""

import re

from .ast import Argument, Default, Definition, ExtAttr, ExtAttrs, Member, Type


class IDLError(Exception):
    def __init__(self, file, line, message):
        super().__init__("%s:%d: %s" % (file, line, message))
        self.file = file
        self.line = line


# WebIDL section 2.1 / grammar appendix: the lexical grammar. Order matters: decimal before integer,
# and the "other" token class is single characters except the ellipsis.
_TOKEN_RE = re.compile(r"""
    (?P<ws>[\t\n\r ]+)
  | (?P<comment>//[^\n]*|/\*(?:[^*]|\*(?!/))*\*/)
  | (?P<decimal>-?(?:(?:[0-9]+\.[0-9]*|[0-9]*\.[0-9]+)(?:[Ee][+-]?[0-9]+)?|[0-9]+[Ee][+-]?[0-9]+))
  | (?P<integer>-?(?:[1-9][0-9]*|0[Xx][0-9A-Fa-f]+|0[0-7]*))
  | (?P<identifier>[_-]?[A-Za-z][0-9A-Z_a-z-]*)
  | (?P<string>"[^"]*")
  | (?P<ellipsis>\.\.\.)
  | (?P<other>[^\t\n\r 0-9A-Za-z])
""", re.X)

# ArgumentNameKeyword (grammar appendix): keywords allowed as argument names.
ARGUMENT_NAME_KEYWORDS = {
    "async", "attribute", "callback", "const", "constructor", "deleter", "dictionary", "enum", "getter",
    "includes", "inherit", "interface", "iterable", "maplike", "mixin", "namespace", "partial", "readonly",
    "required", "setlike", "setter", "static", "stringifier", "typedef", "unrestricted",
}
ATTRIBUTE_NAME_KEYWORDS = {"async", "required"}  # AttributeNameKeyword
OPERATION_NAME_KEYWORDS = {"includes"}           # OperationNameKeyword

BUFFER_TYPES = {
    "ArrayBuffer", "SharedArrayBuffer", "DataView", "Int8Array", "Int16Array", "Int32Array", "Uint8Array",
    "Uint16Array", "Uint32Array", "Uint8ClampedArray", "BigInt64Array", "BigUint64Array", "Float16Array",
    "Float32Array", "Float64Array",
}
STRING_TYPES = {"ByteString", "DOMString", "USVString"}
# Identifiers that are reserved type keywords and cannot name a user type.
_TYPE_KEYWORDS = {"any", "object", "symbol", "boolean", "byte", "octet", "bigint", "undefined", "short", "long",
                  "float", "double", "unsigned", "unrestricted", "sequence", "FrozenArray", "ObservableArray",
                  "record", "Promise", "async_sequence"} | STRING_TYPES | BUFFER_TYPES


class Token:
    __slots__ = ("kind", "text", "line")

    def __init__(self, kind, text, line):
        self.kind = kind
        self.text = text
        self.line = line

    def __repr__(self):
        return "%s(%r)@%d" % (self.kind, self.text, self.line)


def tokenize(text, file="<idl>"):
    tokens = []
    pos, line, n = 0, 1, len(text)
    while pos < n:
        m = _TOKEN_RE.match(text, pos)
        if not m:  # unreachable for str input ("other" matches any single char) but stay defensive
            raise IDLError(file, line, "unexpected character %r" % text[pos])
        kind = m.lastgroup
        tok = m.group(kind)
        if kind not in ("ws", "comment"):
            if kind == "other" and tok == "/" and text.startswith("/*", pos):
                raise IDLError(file, line, "unterminated comment")
            tokens.append(Token(kind, tok, line))
        line += tok.count("\n")
        pos = m.end()
    tokens.append(Token("eof", "", line))
    return tokens


class Parser:
    def __init__(self, text, file="<idl>"):
        self.file = file
        self.toks = tokenize(text, file)
        self.i = 0
        self.depth = 0

    # --- token helpers -----------------------------------------------------------------------------------

    def peek(self, k=0):
        j = min(self.i + k, len(self.toks) - 1)
        return self.toks[j]

    def error(self, message, tok=None):
        tok = tok or self.peek()
        got = "end of file" if tok.kind == "eof" else repr(tok.text)
        raise IDLError(self.file, tok.line, "%s (got %s)" % (message, got))

    def at(self, text):
        t = self.peek()
        return t.kind in ("identifier", "other", "ellipsis") and t.text == text

    def accept(self, text):
        if self.at(text):
            self.i += 1
            return True
        return False

    def expect(self, text):
        if not self.accept(text):
            self.error("expected %r" % text)

    def identifier(self, allowed_keywords=()):
        t = self.peek()
        if t.kind != "identifier":
            self.error("expected an identifier")
        if t.text in _RESERVED and t.text not in allowed_keywords:
            self.error("expected an identifier, not the keyword")
        self.i += 1
        return _unescape(t.text)

    # --- Definitions (grammar: Definitions, Definition) ---------------------------------------------------

    def parse(self):
        defs = []
        while self.peek().kind != "eof":
            ext = self.ext_attrs()
            defs.append(self.definition(ext))
        return defs

    def definition(self, ext):
        line = self.peek().line
        if self.accept("callback"):
            if self.accept("interface"):  # CallbackRestOrInterface
                name = self.identifier()
                members = self.body(self.callback_interface_member)
                self.expect(";")
                return Definition("callback interface", name, members=members, ext_attrs=ext, file=self.file, line=line)
            name = self.identifier()      # CallbackRest
            self.expect("=")
            ret = self.type_()
            self.expect("(")
            args = self.argument_list()
            self.expect(")")
            self.expect(";")
            return Definition("callback", name, type=ret, args=args, ext_attrs=ext, file=self.file, line=line)
        if self.accept("interface"):
            if self.accept("mixin"):
                return self.mixin_rest(ext, False, line)
            return self.interface_rest(ext, False, line)
        if self.accept("partial"):
            if self.accept("interface"):
                if self.accept("mixin"):
                    return self.mixin_rest(ext, True, line)
                return self.interface_rest(ext, True, line)
            if self.accept("dictionary"):
                return self.dictionary_rest(ext, True, line)
            if self.accept("namespace"):
                return self.namespace_rest(ext, True, line)
            self.error("expected interface, dictionary or namespace after 'partial'")
        if self.accept("namespace"):
            return self.namespace_rest(ext, False, line)
        if self.accept("dictionary"):
            return self.dictionary_rest(ext, False, line)
        if self.accept("enum"):
            name = self.identifier()
            self.expect("{")
            values = []
            while True:  # EnumValueList: string ("," string)* ","?
                t = self.peek()
                if t.kind != "string":
                    break
                values.append(t.text[1:-1])
                self.i += 1
                if not self.accept(","):
                    break
            if not values:
                self.error("an enumeration needs at least one value")
            self.expect("}")
            self.expect(";")
            return Definition("enum", name, values=values, ext_attrs=ext, file=self.file, line=line)
        if self.accept("typedef"):
            t = self.type_with_ext_attrs()
            name = self.identifier()
            self.expect(";")
            return Definition("typedef", name, type=t, ext_attrs=ext, file=self.file, line=line)
        if self.peek().kind == "identifier" and self.peek(1).text == "includes":  # IncludesStatement
            target = self.identifier()
            self.expect("includes")
            mixin = self.identifier()
            self.expect(";")
            return Definition("includes", target, mixin=mixin, ext_attrs=ext, file=self.file, line=line)
        self.error("expected a definition")

    def body(self, member_fn):
        self.expect("{")
        members = []
        while not self.at("}"):
            if self.peek().kind == "eof":
                self.error("unterminated definition body")
            ext = self.ext_attrs()
            line = self.peek().line
            m = member_fn(ext)
            m.line = line
            members.append(m)
        self.expect("}")
        return members

    def interface_rest(self, ext, partial, line):
        name = self.identifier()
        inherits = None
        if not partial and self.accept(":"):  # Inheritance
            inherits = self.identifier()
        members = self.body(self.interface_member)
        self.expect(";")
        return Definition("interface", name, partial=partial, inherits=inherits, members=members, ext_attrs=ext,
                          file=self.file, line=line)

    def mixin_rest(self, ext, partial, line):
        name = self.identifier()
        members = self.body(self.mixin_member)
        self.expect(";")
        return Definition("mixin", name, partial=partial, members=members, ext_attrs=ext, file=self.file, line=line)

    def namespace_rest(self, ext, partial, line):
        name = self.identifier()
        members = self.body(self.namespace_member)
        self.expect(";")
        return Definition("namespace", name, partial=partial, members=members, ext_attrs=ext, file=self.file,
                          line=line)

    def dictionary_rest(self, ext, partial, line):
        name = self.identifier()
        inherits = None
        if not partial and self.accept(":"):
            inherits = self.identifier()
        members = self.body(self.dictionary_member)
        self.expect(";")
        return Definition("dictionary", name, partial=partial, inherits=inherits, members=members, ext_attrs=ext,
                          file=self.file, line=line)

    # --- members ----------------------------------------------------------------------------------------

    def interface_member(self, ext):
        # PartialInterfaceMember plus Constructor (InterfaceMember).
        if self.at("constructor"):
            self.i += 1
            self.expect("(")
            args = self.argument_list()
            self.expect(")")
            self.expect(";")
            return Member("constructor", None, args=args, ext_attrs=ext)
        if self.at("const"):
            return self.const_member(ext)
        if self.accept("static"):
            if self.at("readonly") or self.at("attribute"):
                ro = self.accept("readonly")
                return self.attribute_rest(ext, readonly=ro, static=True)
            return self.regular_operation(ext, static=True)
        if self.accept("stringifier"):
            if self.accept(";"):
                return Member("stringifier", None, ext_attrs=ext)
            if self.at("readonly") or self.at("attribute"):
                ro = self.accept("readonly")
                return self.attribute_rest(ext, readonly=ro, stringifier=True)
            return self.regular_operation(ext, stringifier=True)
        if self.accept("inherit"):
            return self.attribute_rest(ext, inherit=True)
        if self.accept("async_iterable") or (self.at("async") and self.peek(1).text == "iterable" and
                                             self.accept("async") and self.accept("iterable")):
            return self.iterable_rest(ext, is_async=True)
        if self.accept("iterable"):
            return self.iterable_rest(ext, is_async=False)
        if self.accept("readonly"):
            if self.accept("maplike"):
                return self.maplike_rest(ext, "maplike", True)
            if self.accept("setlike"):
                return self.maplike_rest(ext, "setlike", True)
            return self.attribute_rest(ext, readonly=True)
        if self.accept("maplike"):
            return self.maplike_rest(ext, "maplike", False)
        if self.accept("setlike"):
            return self.maplike_rest(ext, "setlike", False)
        if self.at("attribute"):
            return self.attribute_rest(ext)
        for special in ("getter", "setter", "deleter"):  # SpecialOperation
            if self.accept(special):
                return self.regular_operation(ext, special=special)
        return self.regular_operation(ext)

    def mixin_member(self, ext):  # MixinMember
        if self.at("const"):
            return self.const_member(ext)
        if self.accept("stringifier"):
            if self.accept(";"):
                return Member("stringifier", None, ext_attrs=ext)
            if self.at("readonly") or self.at("attribute"):
                ro = self.accept("readonly")
                return self.attribute_rest(ext, readonly=ro, stringifier=True)
            return self.regular_operation(ext, stringifier=True)
        if self.at("readonly") or self.at("attribute"):
            ro = self.accept("readonly")
            return self.attribute_rest(ext, readonly=ro)
        return self.regular_operation(ext)

    def namespace_member(self, ext):  # NamespaceMember
        if self.at("const"):
            return self.const_member(ext)
        if self.accept("readonly"):
            return self.attribute_rest(ext, readonly=True)
        return self.regular_operation(ext)

    def callback_interface_member(self, ext):  # CallbackInterfaceMember
        if self.at("const"):
            return self.const_member(ext)
        return self.regular_operation(ext)

    def dictionary_member(self, ext):  # DictionaryMember
        required = self.accept("required")
        t = self.type_with_ext_attrs()
        name = self.identifier(ARGUMENT_NAME_KEYWORDS)
        default = None
        if not required and self.accept("="):
            default = self.default_value()
        self.expect(";")
        return Member("field", name, type=t, required=required, default=default, ext_attrs=ext)

    def const_member(self, ext):  # Const
        self.expect("const")
        t = self.const_type()
        name = self.identifier()
        self.expect("=")
        value = self.const_value()
        self.expect(";")
        return Member("const", name, type=t, value=value, ext_attrs=ext)

    def attribute_rest(self, ext, readonly=False, static=False, stringifier=False, inherit=False):
        if inherit:
            readonly = self.accept("readonly")
        self.expect("attribute")
        t = self.type_with_ext_attrs()
        name = self.identifier(ATTRIBUTE_NAME_KEYWORDS)  # AttributeName
        self.expect(";")
        return Member("attribute", name, type=t, readonly=readonly, static=static, stringifier=stringifier,
                      inherit=inherit, ext_attrs=ext)

    def regular_operation(self, ext, static=False, special=None, stringifier=False):
        ret = self.type_()  # Type or undefined (ReturnType merged into Type)
        name = None
        if self.peek().kind == "identifier" and not self.at("("):
            name = self.identifier(OPERATION_NAME_KEYWORDS)
        if name is None and special is None and not stringifier:
            self.error("an operation needs a name")
        self.expect("(")
        args = self.argument_list()
        self.expect(")")
        self.expect(";")
        return Member("operation", name, type=ret, args=args, static=static, special=special,
                      stringifier=stringifier, ext_attrs=ext)

    def iterable_rest(self, ext, is_async):
        self.expect("<")
        first = self.type_with_ext_attrs()
        second = None
        if self.accept(","):
            second = self.type_with_ext_attrs()
        self.expect(">")
        args = []
        if is_async and self.accept("("):  # OptionalArgumentList
            args = self.argument_list()
            self.expect(")")
        self.expect(";")
        key, value = (first, second) if second is not None else (None, first)
        return Member("async_iterable" if is_async else "iterable", None, key_type=key, value_type=value, args=args,
                      ext_attrs=ext)

    def maplike_rest(self, ext, kind, readonly):
        self.expect("<")
        first = self.type_with_ext_attrs()
        second = None
        if kind == "maplike":
            self.expect(",")
            second = self.type_with_ext_attrs()
        self.expect(">")
        self.expect(";")
        if kind == "maplike":
            return Member(kind, None, key_type=first, value_type=second, readonly=readonly, ext_attrs=ext)
        return Member(kind, None, value_type=first, readonly=readonly, ext_attrs=ext)

    # --- arguments (ArgumentList, Argument, ArgumentRest) ------------------------------------------------

    def argument_list(self):
        self.depth += 1
        try:
            if self.depth > 64:
                self.error("arguments nested too deeply")
            return self._argument_list()
        finally:
            self.depth -= 1

    def _argument_list(self):
        args = []
        if self.at(")"):
            return args
        while True:
            ext = self.ext_attrs()
            if self.accept("optional"):
                t = self.type_with_ext_attrs()
                name = self.identifier(ARGUMENT_NAME_KEYWORDS)
                default = self.default_value() if self.accept("=") else None
                args.append(Argument(name, t, optional=True, default=default, ext_attrs=ext))
            else:
                t = self.type_()
                variadic = self.accept("...")
                name = self.identifier(ARGUMENT_NAME_KEYWORDS)
                args.append(Argument(name, t, variadic=variadic, ext_attrs=ext))
            if not self.accept(","):
                break
        for k, a in enumerate(args[:-1]):
            if a.variadic:
                raise IDLError(self.file, self.peek().line, "variadic argument %s must be last" % a.name)
        return args

    # --- extended attributes (ExtendedAttributeList, section 2.14) ----------------------------------------

    def ext_attrs(self):
        out = ExtAttrs()
        if not self.accept("["):
            return out
        while True:
            name = self.peek()
            if name.kind != "identifier":
                self.error("expected an extended attribute name")
            self.i += 1
            attr = ExtAttr(name.text)
            if self.accept("="):
                if self.accept("("):  # ExtendedAttributeIdentList
                    vals = []
                    while True:
                        t = self.peek()
                        if t.kind not in ("identifier", "string", "integer", "decimal"):
                            self.error("expected an identifier in the list")
                        vals.append(_strip(t))
                        self.i += 1
                        if not self.accept(","):
                            break
                    self.expect(")")
                    attr.value = vals
                elif self.accept("*"):  # ExtendedAttributeWildcard
                    attr.value = "*"
                else:
                    t = self.peek()
                    if t.kind not in ("identifier", "string", "integer", "decimal"):
                        self.error("expected an extended attribute value")
                    attr.value = _strip(t)
                    self.i += 1
                    if self.accept("("):  # ExtendedAttributeNamedArgList
                        attr.args = self.argument_list()
                        self.expect(")")
            elif self.accept("("):  # ExtendedAttributeArgList
                attr.args = self.argument_list()
                self.expect(")")
            out.append(attr)
            if not self.accept(","):
                break
        self.expect("]")
        return out

    # --- types (Type, SingleType, UnionType, DistinguishableType, ...) ------------------------------------

    def type_with_ext_attrs(self):  # TypeWithExtendedAttributes
        ext = self.ext_attrs()
        t = self.type_()
        if ext:
            t.ext_attrs = ExtAttrs(list(ext) + list(t.ext_attrs))
        return t

    def type_(self):
        # Nested generics and unions are bounded so that hostile input is a clean error, not a
        # RecursionError (no webref type nests deeper than 4).
        self.depth += 1
        try:
            if self.depth > 64:
                self.error("types nested too deeply")
            return self._type()
        finally:
            self.depth -= 1

    def _type(self):
        if self.at("("):
            t = self.union_type()
            if self.accept("?"):
                t.nullable = True
            return t
        if self.accept("any"):
            return Type("any")
        if self.accept("undefined"):
            return Type("undefined")
        if self.at("Promise"):
            self.i += 1
            self.expect("<")
            inner = self.type_()
            self.expect(">")
            return Type(None, generic="Promise", args=[inner])
        t = self.distinguishable_type()
        return t

    def union_type(self):
        self.expect("(")
        members = [self.union_member_type()]
        while self.accept("or"):
            members.append(self.union_member_type())
        self.expect(")")
        if len(members) < 2:
            self.error("a union needs at least two member types")
        return Type(None, union=members)

    def union_member_type(self):
        self.depth += 1
        try:
            if self.depth > 64:
                self.error("types nested too deeply")
            return self._union_member_type()
        finally:
            self.depth -= 1

    def _union_member_type(self):
        ext = self.ext_attrs()
        if self.at("("):
            t = self.union_type()
            if self.accept("?"):
                t.nullable = True
        else:
            t = self.distinguishable_type()
        if ext:
            t.ext_attrs = ExtAttrs(list(ext) + list(t.ext_attrs))
        return t

    def distinguishable_type(self):
        t = self.peek()
        if t.kind != "identifier":
            self.error("expected a type")
        name = None
        if t.text in ("unsigned", "unrestricted", "short", "long", "float", "double", "boolean", "byte", "octet",
                      "bigint"):
            name = self.primitive_type()
        elif t.text in STRING_TYPES or t.text in BUFFER_TYPES or t.text in ("object", "symbol", "undefined"):
            self.i += 1
            name = t.text
        elif t.text in ("sequence", "FrozenArray", "ObservableArray", "async_sequence"):
            self.i += 1
            self.expect("<")
            inner = self.type_with_ext_attrs()
            self.expect(">")
            out = Type(None, generic=t.text, args=[inner])
            if self.accept("?"):
                out.nullable = True
            return out
        elif t.text == "record":
            self.i += 1
            self.expect("<")
            k = self.peek()
            if k.text not in STRING_TYPES:
                self.error("record keys must be a string type")
            self.i += 1
            self.expect(",")
            v = self.type_with_ext_attrs()
            self.expect(">")
            out = Type(None, generic="record", args=[Type(k.text), v])
            if self.accept("?"):
                out.nullable = True
            return out
        elif t.text in _RESERVED:
            self.error("expected a type")
        else:
            self.i += 1
            name = _unescape(t.text)
        out = Type(name)
        if self.accept("?"):
            out.nullable = True
        return out

    def primitive_type(self):  # PrimitiveType, UnsignedIntegerType, UnrestrictedFloatType
        if self.accept("boolean"):
            return "boolean"
        if self.accept("byte"):
            return "byte"
        if self.accept("octet"):
            return "octet"
        if self.accept("bigint"):
            return "bigint"
        if self.accept("unrestricted"):
            if self.accept("float"):
                return "unrestricted float"
            self.expect("double")
            return "unrestricted double"
        if self.accept("float"):
            return "float"
        if self.accept("double"):
            return "double"
        prefix = "unsigned " if self.accept("unsigned") else ""
        if self.accept("short"):
            return prefix + "short"
        if self.accept("long"):
            if self.accept("long"):
                return prefix + "long long"
            return prefix + "long"
        self.error("expected an integer type")

    def const_type(self):  # ConstType: PrimitiveType Null | identifier Null
        t = self.peek()
        if t.kind != "identifier":
            self.error("expected a constant type")
        if t.text in ("unsigned", "unrestricted", "short", "long", "float", "double", "boolean", "byte", "octet",
                      "bigint"):
            out = Type(self.primitive_type())
        else:
            out = Type(self.identifier())
        if self.accept("?"):
            out.nullable = True
        return out

    # --- values (ConstValue, DefaultValue) ----------------------------------------------------------------

    def const_value(self):
        t = self.peek()
        if self.accept("true"):
            return Default("bool", True)
        if self.accept("false"):
            return Default("bool", False)
        if t.kind == "integer":
            self.i += 1
            return Default("int", _parse_int(t.text))
        if t.kind == "decimal":
            self.i += 1
            return Default("float", float(t.text))
        if t.kind == "identifier" and t.text in ("Infinity", "-Infinity", "NaN"):
            self.i += 1
            return Default("float", float(t.text.replace("Infinity", "inf").replace("NaN", "nan")))
        self.error("expected a constant value")

    def default_value(self):
        t = self.peek()
        if t.kind == "string":
            self.i += 1
            return Default("string", t.text[1:-1])
        if self.accept("["):
            self.expect("]")
            return Default("sequence")
        if self.accept("{"):
            self.expect("}")
            return Default("dictionary")
        if self.accept("null"):
            return Default("null")
        if self.accept("undefined"):
            return Default("undefined")
        return self.const_value()


# Keywords that may not be used as plain identifiers (definitions, types, member names) unless a grammar
# rule allows them explicitly.
_RESERVED = (ARGUMENT_NAME_KEYWORDS | _TYPE_KEYWORDS | {"or", "optional", "true", "false", "null", "Infinity",
                                                        "-Infinity", "NaN", "async_iterable"}) - {
    "ArrayBuffer", "SharedArrayBuffer", "DataView", "Int8Array", "Int16Array", "Int32Array", "Uint8Array",
    "Uint16Array", "Uint32Array", "Uint8ClampedArray", "BigInt64Array", "BigUint64Array", "Float16Array",
    "Float32Array", "Float64Array", "ByteString", "DOMString", "USVString", "FrozenArray", "ObservableArray",
    "Promise", "async_sequence"}
# Buffer, string and generic type names are reserved as type names but not as member names; operation and
# attribute names never collide with them in practice, so they are excluded above.


def _unescape(name):
    # WebIDL section 2.1: a leading underscore escapes an identifier that would otherwise be a keyword.
    return name[1:] if name.startswith("_") else name


def _strip(tok):
    return tok.text[1:-1] if tok.kind == "string" else tok.text


def _parse_int(text):
    neg = text.startswith("-")
    body = text[1:] if neg else text
    if body[:2] in ("0x", "0X"):
        v = int(body[2:], 16)
    elif len(body) > 1 and body[0] == "0":
        v = int(body[1:], 8)
    else:
        v = int(body, 10)
    return -v if neg else v


def parse(text, file="<idl>"):
    """Returns the list of Definitions of one IDL file; raises IDLError on any syntax error."""
    return Parser(text, file).parse()
