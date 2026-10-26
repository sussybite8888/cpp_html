"""AST of a parsed WebIDL file (WebIDL section 2, grammar appendix)."""


class ExtAttr:
    """One extended attribute (WebIDL section 2.14): [Name], [Name=Ident], [Name="str"], [Name=*],
    [Name=(A,B)], [Name(args)], [Name=Ident(args)]."""
    __slots__ = ("name", "value", "args")

    def __init__(self, name, value=None, args=None):
        self.name = name
        self.value = value  # None, str, or list of str (identifier list)
        self.args = args    # None or list of Argument

    def values(self):
        if self.value is None:
            return []
        return list(self.value) if isinstance(self.value, list) else [self.value]

    def __repr__(self):
        return "ExtAttr(%s=%r)" % (self.name, self.value)


class ExtAttrs(list):
    def get(self, name):
        for a in self:
            if a.name == name:
                return a
        return None

    def has(self, name):
        return self.get(name) is not None


class Type:
    """An IDL type. `name` is a builtin name ("long", "unsigned long", "DOMString", "any", "object",
    "undefined", buffer types) or an identifier; generics set `generic` ("sequence", "FrozenArray",
    "ObservableArray", "record", "Promise", "async_sequence") with `args`; unions set `union`."""
    __slots__ = ("name", "generic", "args", "union", "nullable", "ext_attrs")

    def __init__(self, name=None, generic=None, args=None, union=None, nullable=False, ext_attrs=None):
        self.name = name
        self.generic = generic
        self.args = args or []
        self.union = union
        self.nullable = nullable
        self.ext_attrs = ext_attrs if ext_attrs is not None else ExtAttrs()

    def copy(self):
        return Type(self.name, self.generic, [a.copy() for a in self.args],
                    [u.copy() for u in self.union] if self.union is not None else None, self.nullable,
                    ExtAttrs(self.ext_attrs))

    def __str__(self):
        if self.union is not None:
            s = "(" + " or ".join(str(u) for u in self.union) + ")"
        elif self.generic:
            s = "%s<%s>" % (self.generic, ", ".join(str(a) for a in self.args))
        else:
            s = self.name
        return s + ("?" if self.nullable else "")

    __repr__ = __str__


class Default:
    """A default value: kind in {"bool", "null", "undefined", "int", "float", "string", "sequence",
    "dictionary"}; `value` is the Python value (int/float/str/bool)."""
    __slots__ = ("kind", "value")

    def __init__(self, kind, value=None):
        self.kind = kind
        self.value = value

    def __repr__(self):
        return "Default(%s, %r)" % (self.kind, self.value)


class Argument:
    __slots__ = ("name", "type", "optional", "default", "variadic", "ext_attrs")

    def __init__(self, name, type_, optional=False, default=None, variadic=False, ext_attrs=None):
        self.name = name
        self.type = type_
        self.optional = optional
        self.default = default
        self.variadic = variadic
        self.ext_attrs = ext_attrs if ext_attrs is not None else ExtAttrs()


class Member:
    """An interface, mixin, namespace, callback interface or dictionary member.

    kind: "attribute", "operation", "const", "constructor", "iterable", "async_iterable", "maplike",
          "setlike", "stringifier" (bare `stringifier;`), "field" (dictionary member).
    """
    __slots__ = ("kind", "name", "type", "args", "readonly", "static", "special", "stringifier", "inherit",
                 "required", "default", "value", "key_type", "value_type", "ext_attrs", "line", "origin")

    def __init__(self, kind, name=None, **kw):
        self.kind = kind
        self.name = name
        self.type = kw.get("type")
        self.args = kw.get("args", [])
        self.readonly = kw.get("readonly", False)
        self.static = kw.get("static", False)
        self.special = kw.get("special")          # "getter" / "setter" / "deleter" / None
        self.stringifier = kw.get("stringifier", False)
        self.inherit = kw.get("inherit", False)
        self.required = kw.get("required", False)
        self.default = kw.get("default")
        self.value = kw.get("value")              # const value (Default)
        self.key_type = kw.get("key_type")        # iterable/maplike key, None for value iterables
        self.value_type = kw.get("value_type")
        self.ext_attrs = kw.get("ext_attrs") if kw.get("ext_attrs") is not None else ExtAttrs()
        self.line = kw.get("line", 0)
        self.origin = None  # set by model.py: Origin(file, fragment, partial ext attrs)

    def __repr__(self):
        return "Member(%s %s)" % (self.kind, self.name)


class Definition:
    """kind: "interface", "mixin", "callback interface", "namespace", "dictionary", "enum", "typedef",
    "callback", "includes"."""
    __slots__ = ("kind", "name", "partial", "inherits", "members", "ext_attrs", "file", "line", "values", "type",
                 "args", "mixin")

    def __init__(self, kind, name, **kw):
        self.kind = kind
        self.name = name
        self.partial = kw.get("partial", False)
        self.inherits = kw.get("inherits")
        self.members = kw.get("members", [])
        self.ext_attrs = kw.get("ext_attrs") if kw.get("ext_attrs") is not None else ExtAttrs()
        self.file = kw.get("file", "")
        self.line = kw.get("line", 0)
        self.values = kw.get("values", [])  # enum values
        self.type = kw.get("type")          # typedef type / callback return type
        self.args = kw.get("args", [])      # callback arguments
        self.mixin = kw.get("mixin")        # includes: the mixin name (name = the interface)

    def __repr__(self):
        return "Definition(%s%s %s)" % ("partial " if self.partial else "", self.kind, self.name)
