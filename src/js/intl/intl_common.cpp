// Intl machinery shared by every service: instance classes, the option
// readers of ECMA-402 §9.2.11-§9.2.16, formatted parts, and installIntl()
// (ECMA-402 §8: the Intl object). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <cmath>
#include <cstring>

#include "js/intl/intl.h"
#include "js/intl/intl_internal.h"
#include "js/state.h"

namespace web::js::intl {

// --- instance classes -------------------------------------------------------------------

void Object::mark(JSRuntime* rt, JS_MarkFunc* markFunc) const { JS_MarkValue(rt, cached, markFunc); }

void Object::release(JSRuntime* rt) {
  JS_FreeValueRT(rt, cached);
  cached = JS_UNDEFINED;
}

namespace {

char kClassKeys[static_cast<int>(Kind::Count)];
const char* const kClassNames[] = {"Collator",           "DateTimeFormat", "DisplayNames", "ListFormat",
                                   "Locale",             "NumberFormat",   "PluralRules",  "RelativeTimeFormat",
                                   "Segmenter",          "Segments",       "Segment Iterator"};

void instanceFinalizer(JSRuntime* rt, JSValueConst value) {
  JSClassID id = 0;
  auto* data = static_cast<Object*>(JS_GetAnyOpaque(value, &id));
  if (!data) return;
  data->release(rt);
  delete data;
}

void instanceMark(JSRuntime* rt, JSValueConst value, JS_MarkFunc* markFunc) {
  JSClassID id = 0;
  auto* data = static_cast<Object*>(JS_GetAnyOpaque(value, &id));
  if (data) data->mark(rt, markFunc);
}

// %Intl%.X.supportedLocalesOf(locales [, options]) (e.g. §15.2.2).
JSValue supportedLocalesOfFunction(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  return supportedLocalesOf(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED);
}

}  // namespace

JSClassID classId(JSContext* ctx, Kind kind) {
  int i = static_cast<int>(kind);
  JSClassDef def{};
  def.class_name = kClassNames[i];
  def.finalizer = instanceFinalizer;
  def.gc_mark = instanceMark;
  return internalClassId(JS_GetRuntime(ctx), &kClassKeys[i], def);
}

JSValue newInstance(JSContext* ctx, JSValueConst newTarget, Kind kind, Object* data) {
  JSClassID id = classId(ctx, kind);
  JSValue proto = JS_UNDEFINED;
  if (JS_IsObject(newTarget)) {
    proto = JS_GetPropertyStr(ctx, newTarget, "prototype");
    if (JS_IsException(proto)) {
      delete data;
      return JS_EXCEPTION;
    }
  }
  if (!JS_IsObject(proto)) {
    JS_FreeValue(ctx, proto);
    proto = JS_GetClassProto(ctx, id);
  }
  JSValue obj = JS_NewObjectProtoClass(ctx, proto, id);
  JS_FreeValue(ctx, proto);
  if (JS_IsException(obj)) {
    delete data;
    return obj;
  }
  JS_SetOpaque(obj, data);
  return obj;
}

Object* unwrapAny(JSContext* ctx, JSValueConst value, Kind kind, const char* method) {
  JSClassID id = classId(ctx, kind);
  if (JS_GetClassID(value) == id) {
    if (auto* data = static_cast<Object*>(JS_GetOpaque(value, id))) return data;
  }
  JS_ThrowTypeError(ctx, "Method Intl.%s.prototype.%s called on incompatible receiver", kClassNames[static_cast<int>(kind)],
                    method);
  return nullptr;
}

JSValueConst installConstructor(JSContext* ctx, JSValueConst intl, const ConstructorSpec& spec) {
  JSClassID id = classId(ctx, spec.kind);
  JSValue proto = JS_NewObject(ctx);
  JS_SetPropertyFunctionList(ctx, proto, spec.protoFns, spec.protoCount);
  std::string tag = std::string("Intl.") + spec.name;
  defineToStringTag(ctx, proto, tag.c_str());
  JSValue ctor = JS_NewCFunction2(ctx, spec.constructor, spec.name, spec.length,
                                  spec.callable ? JS_CFUNC_constructor_or_func : JS_CFUNC_constructor, 0);
  JS_SetConstructor(ctx, ctor, proto);
  if (spec.kind != Kind::Locale) {
    JS_DefinePropertyValueStr(ctx, ctor, "supportedLocalesOf",
                              JS_NewCFunction(ctx, supportedLocalesOfFunction, "supportedLocalesOf", 1),
                              JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  }
  JS_SetClassProto(ctx, id, proto);
  JS_DefinePropertyValueStr(ctx, intl, spec.name, ctor, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  return ctor;
}

void installInternalPrototype(JSContext* ctx, Kind kind, JSValueConst parent, const JSCFunctionListEntry* fns,
                              int count, const char* toStringTag) {
  JSValue proto = JS_NewObjectProto(ctx, parent);
  JS_SetPropertyFunctionList(ctx, proto, fns, count);
  if (toStringTag) defineToStringTag(ctx, proto, toStringTag);
  JS_SetClassProto(ctx, classId(ctx, kind), proto);
}

// --- options --------------------------------------------------------------------------------

JSValue getOptionsObject(JSContext* ctx, JSValueConst options) {
  if (JS_IsUndefined(options)) return JS_NewObjectProto(ctx, JS_NULL);
  if (JS_IsObject(options)) return JS_DupValue(ctx, options);
  return JS_ThrowTypeError(ctx, "Options must be an object");
}

JSValue coerceOptionsToObject(JSContext* ctx, JSValueConst options) {
  if (JS_IsUndefined(options)) return JS_NewObjectProto(ctx, JS_NULL);
  return JS_ToObject(ctx, options);
}

bool getAnyStringOption(JSContext* ctx, JSValueConst options, const char* name, std::optional<std::string>& out) {
  out.reset();
  JSValue v = JS_GetPropertyStr(ctx, options, name);
  if (JS_IsException(v)) return false;
  if (JS_IsUndefined(v)) return true;
  std::string s;
  bool ok = toUtf8Checked(ctx, v, s);
  JS_FreeValue(ctx, v);
  if (ok) out = std::move(s);
  return ok;
}

bool getStringOption(JSContext* ctx, JSValueConst options, const char* name,
                     std::initializer_list<const char*> values, const char* fallback, std::string& out) {
  std::optional<std::string> v;
  if (!getAnyStringOption(ctx, options, name, v)) return false;
  if (!v) {
    out = fallback ? fallback : "";
    return true;
  }
  if (values.size()) {
    bool found = false;
    for (const char* allowed : values) found = found || *v == allowed;
    if (!found) {
      JS_ThrowRangeError(ctx, "Value %s out of range for Intl options property %s", v->c_str(), name);
      return false;
    }
  }
  out = std::move(*v);
  return true;
}

bool getBoolOption(JSContext* ctx, JSValueConst options, const char* name, int& out) {
  JSValue v = JS_GetPropertyStr(ctx, options, name);
  if (JS_IsException(v)) return false;
  out = JS_IsUndefined(v) ? -1 : JS_ToBool(ctx, v);
  JS_FreeValue(ctx, v);
  return true;
}

bool defaultNumberOption(JSContext* ctx, JSValueConst value, int min, int max, int fallback, int& out) {
  if (JS_IsUndefined(value)) {
    out = fallback;
    return true;
  }
  double d;
  if (JS_ToFloat64(ctx, &d, value) < 0) return false;
  if (std::isnan(d) || d < min || d > max) {
    JS_ThrowRangeError(ctx, "Value out of range (must be between %d and %d)", min, max);
    return false;
  }
  out = static_cast<int>(std::floor(d));
  return true;
}

bool getNumberOption(JSContext* ctx, JSValueConst options, const char* name, int min, int max, int fallback, int& out) {
  JSValue v = JS_GetPropertyStr(ctx, options, name);
  if (JS_IsException(v)) return false;
  bool ok = defaultNumberOption(ctx, v, min, max, fallback, out);
  if (!ok && !JS_IsUndefined(v)) {
    // Name the option in the message, as V8 does.
    JS_FreeValue(ctx, JS_GetException(ctx));
    JS_ThrowRangeError(ctx, "%s value is out of range.", name);
  }
  JS_FreeValue(ctx, v);
  return ok;
}

// --- strings --------------------------------------------------------------------------------

bool toUtf8Checked(JSContext* ctx, JSValueConst value, std::string& out) {
  size_t len = 0;
  const char* s = JS_ToCStringLen(ctx, &len, value);
  if (!s) return false;
  out.assign(s, len);
  JS_FreeCString(ctx, s);
  return true;
}

std::string toUtf8(JSContext* ctx, JSValueConst value) {
  std::string out;
  toUtf8Checked(ctx, value, out);
  return out;
}

std::string asciiLower(std::string_view s) {
  std::string out(s);
  for (char& c : out)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  return out;
}

std::string asciiUpper(std::string_view s) {
  std::string out(s);
  for (char& c : out)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
  return out;
}

bool isAsciiAlpha(std::string_view s) {
  for (char c : s)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return false;
  return true;
}

bool isAsciiDigits(std::string_view s) {
  for (char c : s)
    if (c < '0' || c > '9') return false;
  return true;
}

bool isAsciiAlnum(std::string_view s) {
  for (char c : s)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
  return true;
}

size_t codePointCount(std::string_view utf8) {
  size_t n = 0;
  for (unsigned char c : utf8) n += (c & 0xC0) != 0x80;
  return n;
}

// --- parts ----------------------------------------------------------------------------------

std::string joinParts(const Parts& parts) {
  std::string out;
  for (const Part& p : parts) out += p.value;
  return out;
}

// FormatNumericToParts-style arrays (e.g. ECMA-402 §15.5.7): one
// {type, value[, source][, unit]} object per part.
JSValue partsToArray(JSContext* ctx, const Parts& parts) {
  JSValue array = JS_NewArray(ctx);
  uint32_t i = 0;
  for (const Part& p : parts) {
    JSValue o = JS_NewObject(ctx);
    JS_DefinePropertyValueStr(ctx, o, "type", JS_NewStringLen(ctx, p.type.data(), p.type.size()), JS_PROP_C_W_E);
    JS_DefinePropertyValueStr(ctx, o, "value", JS_NewStringLen(ctx, p.value.data(), p.value.size()), JS_PROP_C_W_E);
    if (!p.source.empty())
      JS_DefinePropertyValueStr(ctx, o, "source", JS_NewString(ctx, p.source.c_str()), JS_PROP_C_W_E);
    if (!p.unit.empty()) JS_DefinePropertyValueStr(ctx, o, "unit", JS_NewString(ctx, p.unit.c_str()), JS_PROP_C_W_E);
    JS_DefinePropertyValueUint32(ctx, array, i++, o, JS_PROP_C_W_E);
  }
  return array;
}

JSValue makeObject(JSContext* ctx, std::vector<std::pair<const char*, JSValue>> props) {
  JSValue o = JS_NewObject(ctx);
  for (auto& [name, value] : props) JS_DefinePropertyValueStr(ctx, o, name, value, JS_PROP_C_W_E);
  return o;
}

// --- the Intl object ------------------------------------------------------------------------

namespace {

// Intl.getCanonicalLocales(locales) (§8.3.1).
JSValue getCanonicalLocales(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  std::vector<std::string> list;
  if (!canonicalizeLocaleList(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, list)) return JS_EXCEPTION;
  JSValue array = JS_NewArray(ctx);
  for (uint32_t i = 0; i < list.size(); ++i)
    JS_DefinePropertyValueUint32(ctx, array, i, JS_NewString(ctx, list[i].c_str()), JS_PROP_C_W_E);
  return array;
}

}  // namespace

JSValue supportedValuesOf(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv);

}  // namespace web::js::intl

namespace web::js {

void installIntl(Realm& realm) {
  JSContext* ctx = context(realm);
  JSValueConst g = global(realm);
  JSValue intl = JS_NewObject(ctx);
  defineToStringTag(ctx, intl, "Intl");
  JS_DefinePropertyValueStr(ctx, intl, "getCanonicalLocales",
                            JS_NewCFunction(ctx, intl::getCanonicalLocales, "getCanonicalLocales", 1),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_DefinePropertyValueStr(ctx, intl, "supportedValuesOf",
                            JS_NewCFunction(ctx, intl::supportedValuesOf, "supportedValuesOf", 1),
                            JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  intl::installCollator(ctx, intl);
  intl::installDateTimeFormat(ctx, intl);
  intl::installDisplayNames(ctx, intl);
  intl::installListFormat(ctx, intl);
  intl::installLocale(ctx, intl);
  intl::installNumberFormat(ctx, intl);
  intl::installPluralRules(ctx, intl);
  intl::installRelativeTimeFormat(ctx, intl);
  intl::installSegmenter(ctx, intl);
  intl::installLocaleSensitiveBuiltins(ctx, g, intl);
  JS_DefinePropertyValueStr(ctx, g, "Intl", intl, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
