// The locale-sensitive built-ins of ECMA-402 §19, replacing QuickJS's
// locale-free versions: String.prototype.localeCompare (§19.1.1),
// toLocaleLowerCase / toLocaleUpperCase with the Turkic dotted-i rules
// (§19.1.2-§19.1.3, SpecialCasing.txt), Number / BigInt / Date toLocale*
// (§19.2.1, §19.3.1, §19.4.1-§19.4.3) and Array / %TypedArray%
// toLocaleString (§19.5.1, §23.2.3.31). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <cmath>

#include "js/intl/intl_internal.h"

namespace web::js::intl {

namespace {

JSValueConst arg(int argc, JSValueConst* argv, int i) { return i < argc ? argv[i] : JS_UNDEFINED; }

// String.prototype.localeCompare(that [, locales [, options]]).
JSValue localeCompare(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(thisVal) || JS_IsNull(thisVal))
    return JS_ThrowTypeError(ctx, "String.prototype.localeCompare called on null or undefined");
  return collatorCompareStrings(ctx, thisVal, arg(argc, argv, 0), arg(argc, argv, 1), arg(argc, argv, 2));
}

// TransformCase (§19.1.2.1): Turkish and Azeri map i <-> İ and ı <-> I;
// every other language uses the default (locale-independent) mappings.
JSValue transformCase(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int upper, JSValueConst* data) {
  if (JS_IsUndefined(thisVal) || JS_IsNull(thisVal))
    return JS_ThrowTypeError(ctx, "String.prototype.toLocale%sCase called on null or undefined", upper ? "Upper" : "Lower");
  std::optional<String> s = toStringValue(ctx, thisVal);
  if (!s) return JS_EXCEPTION;
  std::vector<std::string> locales;
  if (!canonicalizeLocaleList(ctx, arg(argc, argv, 0), locales)) return JS_EXCEPTION;
  std::string language = locales.empty() ? "en" : parseLanguageTag(locales.front())->language;
  String input = *s;
  if (language == "tr" || language == "az") {
    std::u16string out;
    StringView v = input.view();
    for (size_t i = 0; i < v.size(); ++i) {
      char16_t c = v[i];
      if (upper && c == u'i') {
        out += u'İ';
      } else if (!upper && c == u'I') {
        bool dotAbove = i + 1 < v.size() && v[i + 1] == u'̇';
        out += dotAbove ? u'i' : u'ı';
        if (dotAbove) ++i;
      } else if (!upper && c == u'İ') {
        out += u'i';
      } else {
        out += c;
      }
    }
    input = String(StringView(out));
  }
  JSValue str = newString(ctx, input);
  JSValue r = JS_Call(ctx, data[0], str, 0, nullptr);
  JS_FreeValue(ctx, str);
  return r;
}

// Number.prototype.toLocaleString (§19.2.1): thisNumberValue first.
JSValue numberToLocale(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int, JSValueConst* data) {
  JSValue x = JS_Call(ctx, data[0], thisVal, 0, nullptr);  // Number.prototype.valueOf
  if (JS_IsException(x)) return x;
  JSValue r = numberToLocaleString(ctx, x, arg(argc, argv, 0), arg(argc, argv, 1));
  JS_FreeValue(ctx, x);
  return r;
}

// Date.prototype.toLocale{,Date,Time}String (§19.4.1-§19.4.3).
JSValue dateToLocale(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int magic, JSValueConst* data) {
  JSValue tv = JS_Call(ctx, data[0], thisVal, 0, nullptr);  // Date.prototype.getTime (thisTimeValue)
  if (JS_IsException(tv)) return tv;
  double t;
  int ok = JS_ToFloat64(ctx, &t, tv);
  JS_FreeValue(ctx, tv);
  if (ok < 0) return JS_EXCEPTION;
  static const char* const kRequired[] = {"any", "date", "time"};
  static const char* const kDefaults[] = {"all", "date", "time"};
  return dateToLocaleString(ctx, t, arg(argc, argv, 0), arg(argc, argv, 1), kRequired[magic], kDefaults[magic]);
}

// Array.prototype.toLocaleString (§19.5.1) and %TypedArray%'s: each
// element's toLocaleString(locales, options), joined with ",".
JSValue arrayToLocale(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  JSValue o = JS_ToObject(ctx, thisVal);
  if (JS_IsException(o)) return o;
  int64_t len = 0;
  if (JS_GetLength(ctx, o, &len) < 0) {
    JS_FreeValue(ctx, o);
    return JS_EXCEPTION;
  }
  std::u16string out;
  JSValue args[2] = {JS_DupValue(ctx, arg(argc, argv, 0)), JS_DupValue(ctx, arg(argc, argv, 1))};
  bool ok = true;
  for (int64_t k = 0; k < len && ok; ++k) {
    if (k > 0) out += u',';
    if (out.size() > (1u << 28)) {
      JS_ThrowRangeError(ctx, "Invalid string length");
      ok = false;
      break;
    }
    JSValue element = JS_GetPropertyInt64(ctx, o, k);
    if (JS_IsException(element)) {
      ok = false;
      break;
    }
    if (!JS_IsUndefined(element) && !JS_IsNull(element)) {
      JSValue method = JS_GetPropertyStr(ctx, element, "toLocaleString");
      JSValue r = JS_IsException(method) ? JS_EXCEPTION : JS_Call(ctx, method, element, 2, args);
      JS_FreeValue(ctx, method);
      std::optional<String> s = JS_IsException(r) ? std::nullopt : toStringValue(ctx, r);
      JS_FreeValue(ctx, r);
      if (!s) ok = false;
      else out += s->view();
    }
    JS_FreeValue(ctx, element);
  }
  JS_FreeValue(ctx, args[0]);
  JS_FreeValue(ctx, args[1]);
  JS_FreeValue(ctx, o);
  if (!ok) return JS_EXCEPTION;
  return newString(ctx, String(StringView(out)));
}

void define(JSContext* ctx, JSValueConst target, const char* name, JSValue fn) {
  JS_DefinePropertyValueStr(ctx, target, name, fn, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

JSValue prototypeOf(JSContext* ctx, JSValueConst global, const char* ctor) {
  JSValue c = JS_GetPropertyStr(ctx, global, ctor);
  JSValue proto = JS_IsObject(c) ? JS_GetPropertyStr(ctx, c, "prototype") : JS_UNDEFINED;
  JS_FreeValue(ctx, c);
  return proto;
}

// A function that receives `captured` (an intrinsic) as its data.
JSValue withIntrinsic(JSContext* ctx, JSCFunctionData* fn, const char* name, int length, int magic, JSValueConst captured) {
  JSValue f = JS_NewCFunctionData(ctx, fn, length, magic, 1, &captured);
  JSAtom nameAtom = JS_NewAtom(ctx, "name");
  JS_DefinePropertyValue(ctx, f, nameAtom, JS_NewString(ctx, name), JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, nameAtom);
  return f;
}

}  // namespace

void installLocaleSensitiveBuiltins(JSContext* ctx, JSValueConst global, JSValueConst) {
  JSValue string = prototypeOf(ctx, global, "String");
  if (JS_IsObject(string)) {
    define(ctx, string, "localeCompare", JS_NewCFunction(ctx, localeCompare, "localeCompare", 1));
    JSValue lower = JS_GetPropertyStr(ctx, string, "toLowerCase");
    JSValue upper = JS_GetPropertyStr(ctx, string, "toUpperCase");
    define(ctx, string, "toLocaleLowerCase", withIntrinsic(ctx, transformCase, "toLocaleLowerCase", 0, 0, lower));
    define(ctx, string, "toLocaleUpperCase", withIntrinsic(ctx, transformCase, "toLocaleUpperCase", 0, 1, upper));
    JS_FreeValue(ctx, lower);
    JS_FreeValue(ctx, upper);
  }
  for (const char* ctor : {"Number", "BigInt"}) {
    JSValue proto = prototypeOf(ctx, global, ctor);
    if (!JS_IsObject(proto)) continue;
    JSValue valueOf = JS_GetPropertyStr(ctx, proto, "valueOf");
    define(ctx, proto, "toLocaleString", withIntrinsic(ctx, numberToLocale, "toLocaleString", 0, 0, valueOf));
    JS_FreeValue(ctx, valueOf);
    JS_FreeValue(ctx, proto);
  }
  JSValue date = prototypeOf(ctx, global, "Date");
  if (JS_IsObject(date)) {
    JSValue getTime = JS_GetPropertyStr(ctx, date, "getTime");
    define(ctx, date, "toLocaleString", withIntrinsic(ctx, dateToLocale, "toLocaleString", 0, 0, getTime));
    define(ctx, date, "toLocaleDateString", withIntrinsic(ctx, dateToLocale, "toLocaleDateString", 0, 1, getTime));
    define(ctx, date, "toLocaleTimeString", withIntrinsic(ctx, dateToLocale, "toLocaleTimeString", 0, 2, getTime));
    JS_FreeValue(ctx, getTime);
  }
  JS_FreeValue(ctx, date);
  JSValue array = prototypeOf(ctx, global, "Array");
  if (JS_IsObject(array)) define(ctx, array, "toLocaleString", JS_NewCFunction(ctx, arrayToLocale, "toLocaleString", 0));
  JS_FreeValue(ctx, array);
  JSValue int8 = prototypeOf(ctx, global, "Int8Array");
  if (JS_IsObject(int8)) {
    JSValue typedArray = JS_GetPrototype(ctx, int8);
    if (JS_IsObject(typedArray))
      define(ctx, typedArray, "toLocaleString", JS_NewCFunction(ctx, arrayToLocale, "toLocaleString", 0));
    JS_FreeValue(ctx, typedArray);
  }
  JS_FreeValue(ctx, int8);
  JS_FreeValue(ctx, string);
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
