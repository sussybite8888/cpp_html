// Intl.ListFormat (ECMA-402 §13) and Intl.RelativeTimeFormat (§17) with the
// CLDR en list patterns and relative-time data: CreatePartsFromList
// (§13.5.2), StringListFromIterable (§13.5.6), SingularRelativeTimeUnit
// (§17.5.1) and PartitionRelativeTimePattern (§17.5.2). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <cmath>
#include <cstring>

#include "js/intl/number_format.h"

namespace web::js::intl {

namespace {

// --- Intl.ListFormat ------------------------------------------------------------------------

struct ListFormatData final : Object {
  std::string locale;
  std::string type = "conjunction";
  std::string style = "long";
};

// CLDR en listPatterns: the pair pattern and the end pattern ("{0}" … "{1}");
// start and middle are always "{0}, {1}" except unit-narrow ("{0} {1}").
struct ListPatterns {
  const char* pairSep;
  const char* middleSep;
  const char* endSep;
};

ListPatterns listPatterns(const std::string& type, const std::string& style) {
  if (type == "disjunction") return {" or ", ", ", ", or "};
  if (type == "unit") return style == "narrow" ? ListPatterns{" ", " ", " "} : ListPatterns{", ", ", ", ", "};
  if (style == "short") return {" & ", ", ", ", & "};
  if (style == "narrow") return {", ", ", ", ", "};
  return {" and ", ", ", ", and "};
}

JSValue listFormatConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, requested)) return JS_EXCEPTION;
  JSValue options = getOptionsObject(ctx, argc > 1 ? argv[1] : JS_UNDEFINED);
  if (JS_IsException(options)) return options;
  auto* data = new ListFormatData();
  std::string matcher;
  bool ok = getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) &&
            getStringOption(ctx, options, "type", {"conjunction", "disjunction", "unit"}, "conjunction", data->type) &&
            getStringOption(ctx, options, "style", {"long", "short", "narrow"}, "long", data->style);
  JS_FreeValue(ctx, options);
  if (!ok) {
    delete data;
    return JS_EXCEPTION;
  }
  data->locale = resolveLocale(requested, {}).locale;
  return newInstance(ctx, newTarget, Kind::ListFormat, data);
}

// StringListFromIterable (§13.5.6). A list longer than 2^20 elements is a
// RangeError (an unbounded iterator must not exhaust memory).
bool stringListFromIterable(JSContext* ctx, JSValueConst iterable, std::vector<std::string>& out) {
  if (JS_IsUndefined(iterable)) return true;
  JSAtom iteratorAtom = wellKnownSymbol(ctx, "iterator");
  JSValue method = JS_GetProperty(ctx, iterable, iteratorAtom);
  JS_FreeAtom(ctx, iteratorAtom);
  if (JS_IsException(method)) return false;
  if (!JS_IsFunction(ctx, method)) {
    JS_FreeValue(ctx, method);
    JS_ThrowTypeError(ctx, "object is not iterable");
    return false;
  }
  JSValue iterator = JS_Call(ctx, method, iterable, 0, nullptr);
  JS_FreeValue(ctx, method);
  if (JS_IsException(iterator)) return false;
  JSValue next = JS_GetPropertyStr(ctx, iterator, "next");
  bool ok = !JS_IsException(next);
  auto closeIterator = [&] {
    JSValue ret = JS_GetPropertyStr(ctx, iterator, "return");
    if (JS_IsFunction(ctx, ret)) JS_FreeValue(ctx, JS_Call(ctx, ret, iterator, 0, nullptr));
    JS_FreeValue(ctx, ret);
  };
  while (ok) {
    JSValue result = JS_Call(ctx, next, iterator, 0, nullptr);
    if (JS_IsException(result)) {
      ok = false;
      break;
    }
    JSValue done = JS_GetPropertyStr(ctx, result, "done");
    int isDone = JS_ToBool(ctx, done);
    JS_FreeValue(ctx, done);
    if (isDone) {
      JS_FreeValue(ctx, result);
      break;
    }
    JSValue value = JS_GetPropertyStr(ctx, result, "value");
    JS_FreeValue(ctx, result);
    if (!JS_IsString(value) || out.size() >= (1u << 20)) {
      JS_FreeValue(ctx, value);
      closeIterator();
      if (out.size() >= (1u << 20)) JS_ThrowRangeError(ctx, "Too many list elements");
      else JS_ThrowTypeError(ctx, "Iterable yielded a value that is not a string");
      ok = false;
      break;
    }
    out.push_back(toUtf8(ctx, value));
    JS_FreeValue(ctx, value);
  }
  JS_FreeValue(ctx, next);
  JS_FreeValue(ctx, iterator);
  return ok;
}

// CreatePartsFromList (§13.5.2).
Parts listParts(const ListFormatData& lf, const std::vector<std::string>& list) {
  Parts parts;
  ListPatterns p = listPatterns(lf.type, lf.style);
  for (size_t i = 0; i < list.size(); ++i) {
    if (i > 0) {
      const char* sep = list.size() == 2 ? p.pairSep : i + 1 == list.size() ? p.endSep : p.middleSep;
      parts.push_back({"literal", sep, "", ""});
    }
    parts.push_back({"element", list[i], "", ""});
  }
  return parts;
}

JSValue listFormatFormat(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int toParts) {
  auto* lf = unwrap<ListFormatData>(ctx, thisVal, Kind::ListFormat, toParts ? "formatToParts" : "format");
  if (!lf) return JS_EXCEPTION;
  std::vector<std::string> list;
  if (!stringListFromIterable(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, list)) return JS_EXCEPTION;
  Parts parts = listParts(*lf, list);
  if (toParts) return partsToArray(ctx, parts);
  std::string s = joinParts(parts);
  return JS_NewStringLen(ctx, s.data(), s.size());
}

JSValue listFormatResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  auto* lf = unwrap<ListFormatData>(ctx, thisVal, Kind::ListFormat, "resolvedOptions");
  if (!lf) return JS_EXCEPTION;
  return makeObject(ctx, {{"locale", JS_NewString(ctx, lf->locale.c_str())},
                          {"type", JS_NewString(ctx, lf->type.c_str())},
                          {"style", JS_NewString(ctx, lf->style.c_str())}});
}

const JSCFunctionListEntry kListFormatProto[] = {
    JS_CFUNC_MAGIC_DEF("format", 1, listFormatFormat, 0),
    JS_CFUNC_MAGIC_DEF("formatToParts", 1, listFormatFormat, 1),
    JS_CFUNC_DEF("resolvedOptions", 0, listFormatResolvedOptions),
};

// --- Intl.RelativeTimeFormat ----------------------------------------------------------------

struct RelativeTimeFormatData final : Object {
  std::string locale;
  std::string numberingSystem = "latn";
  std::string style = "long";
  bool numericAuto = false;
};

const char* const kUnits[] = {"second", "minute", "hour", "day", "week", "month", "quarter", "year"};

// CLDR en relative-time unit names: long one/other, short one/other, narrow.
struct UnitNames {
  const char* longOne;
  const char* longOther;
  const char* shortOne;
  const char* shortOther;
  const char* narrow;
};
const UnitNames kUnitNames[] = {
    {" second", " seconds", " sec.", " sec.", "s"}, {" minute", " minutes", " min.", " min.", "m"},
    {" hour", " hours", " hr.", " hr.", "h"},       {" day", " days", " day", " days", "d"},
    {" week", " weeks", " wk.", " wk.", "w"},       {" month", " months", " mo.", " mo.", "mo"},
    {" quarter", " quarters", " qtr.", " qtrs.", "q"}, {" year", " years", " yr.", " yr.", "y"},
};

// The numeric "auto" phrases (CLDR relativeType -1/0/+1); null where en
// has none.
const char* autoPhrase(int unit, int value, bool longStyle) {
  static const char* const kDay[] = {"yesterday", "today", "tomorrow"};
  static const char* const kLongNames[] = {nullptr, "minute", "hour", nullptr, "week", "month", "quarter", "year"};
  static const char* const kShortNames[] = {nullptr, "minute", "hour", nullptr, "wk.", "mo.", "qtr.", "yr."};
  thread_local std::string phrase;
  if (unit == 0) return value == 0 ? "now" : nullptr;
  if (unit == 3) return kDay[value + 1];
  if (unit == 1 || unit == 2) {
    if (value != 0) return nullptr;
    phrase = std::string("this ") + kLongNames[unit];
    return phrase.c_str();
  }
  phrase = std::string(value < 0 ? "last " : value == 0 ? "this " : "next ") + (longStyle ? kLongNames[unit] : kShortNames[unit]);
  return phrase.c_str();
}

JSValue relativeTimeFormatConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, requested)) return JS_EXCEPTION;
  JSValue options = coerceOptionsToObject(ctx, argc > 1 ? argv[1] : JS_UNDEFINED);
  if (JS_IsException(options)) return options;
  auto* data = new RelativeTimeFormatData();
  std::string matcher, numeric;
  std::optional<std::string> nu;
  bool ok = getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) &&
            getAnyStringOption(ctx, options, "numberingSystem", nu);
  if (ok && nu && !isUnicodeType(*nu)) ok = thrown(JS_ThrowRangeError(ctx, "Invalid numberingSystem : %s", nu->c_str()));
  ok = ok && getStringOption(ctx, options, "style", {"long", "short", "narrow"}, "long", data->style) &&
       getStringOption(ctx, options, "numeric", {"always", "auto"}, "always", numeric);
  JS_FreeValue(ctx, options);
  if (!ok) {
    delete data;
    return JS_EXCEPTION;
  }
  ResolvedLocale r = resolveLocale(requested, {{"nu", nu.value_or(""), {"latn"}}});
  data->locale = r.locale;
  data->numberingSystem = r.values["nu"];
  data->numericAuto = numeric == "auto";
  return newInstance(ctx, newTarget, Kind::RelativeTimeFormat, data);
}

// PartitionRelativeTimePattern (§17.5.2).
bool relativeTimeParts(JSContext* ctx, const RelativeTimeFormatData& rtf, JSValueConst valueArg, JSValueConst unitArg,
                       Parts& out) {
  double value;
  if (JS_ToFloat64(ctx, &value, valueArg) < 0) return false;
  std::string unitName;
  if (!toUtf8Checked(ctx, unitArg, unitName)) return false;
  if (!std::isfinite(value)) {
    JS_ThrowRangeError(ctx, "Invalid time value");
    return false;
  }
  // SingularRelativeTimeUnit (§17.5.1).
  if (unitName.size() > 1 && unitName.back() == 's') unitName.pop_back();
  int unit = -1;
  for (int i = 0; i < 8; ++i)
    if (unitName == kUnits[i]) unit = i;
  if (unit < 0) {
    JS_ThrowRangeError(ctx, "Invalid unit argument for format() '%s'", unitName.c_str());
    return false;
  }
  if (rtf.numericAuto && (value == -1 || value == 0 || value == 1)) {
    if (const char* phrase = autoPhrase(unit, static_cast<int>(value), rtf.style == "long")) {
      out.push_back({"literal", phrase, "", ""});
      return true;
    }
  }
  bool past = std::signbit(value);
  NumberFormatConfig nf;
  Parts number = formatNumberToParts(nf, Decimal::fromDouble(std::fabs(value)));
  std::string digits;
  for (const Part& p : number)
    if (p.type == "integer" || p.type == "decimal" || p.type == "fraction") digits += p.value;
  bool plural = std::strcmp(pluralCategory(digits, false), "one") != 0;
  const UnitNames& names = kUnitNames[unit];
  std::string name = rtf.style == "long"    ? (plural ? names.longOther : names.longOne)
                     : rtf.style == "short" ? (plural ? names.shortOther : names.shortOne)
                                            : names.narrow;
  if (!past) out.push_back({"literal", "in ", "", ""});
  for (Part& p : number) {
    p.unit = kUnits[unit];
    out.push_back(p);
  }
  out.push_back({"literal", name + (past ? " ago" : ""), "", ""});
  return true;
}

JSValue relativeTimeFormatFormat(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int toParts) {
  auto* rtf = unwrap<RelativeTimeFormatData>(ctx, thisVal, Kind::RelativeTimeFormat, toParts ? "formatToParts" : "format");
  if (!rtf) return JS_EXCEPTION;
  Parts parts;
  if (!relativeTimeParts(ctx, *rtf, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED, parts))
    return JS_EXCEPTION;
  if (toParts) return partsToArray(ctx, parts);
  std::string s = joinParts(parts);
  return JS_NewStringLen(ctx, s.data(), s.size());
}

JSValue relativeTimeFormatResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  auto* rtf = unwrap<RelativeTimeFormatData>(ctx, thisVal, Kind::RelativeTimeFormat, "resolvedOptions");
  if (!rtf) return JS_EXCEPTION;
  return makeObject(ctx, {{"locale", JS_NewString(ctx, rtf->locale.c_str())},
                          {"style", JS_NewString(ctx, rtf->style.c_str())},
                          {"numeric", JS_NewString(ctx, rtf->numericAuto ? "auto" : "always")},
                          {"numberingSystem", JS_NewString(ctx, rtf->numberingSystem.c_str())}});
}

const JSCFunctionListEntry kRelativeTimeFormatProto[] = {
    JS_CFUNC_MAGIC_DEF("format", 2, relativeTimeFormatFormat, 0),
    JS_CFUNC_MAGIC_DEF("formatToParts", 2, relativeTimeFormatFormat, 1),
    JS_CFUNC_DEF("resolvedOptions", 0, relativeTimeFormatResolvedOptions),
};

}  // namespace

void installListFormat(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::ListFormat, "ListFormat", listFormatConstructor, 0, kListFormatProto,
                      static_cast<int>(sizeof(kListFormatProto) / sizeof(kListFormatProto[0])), false});
}

void installRelativeTimeFormat(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::RelativeTimeFormat, "RelativeTimeFormat", relativeTimeFormatConstructor, 0,
                      kRelativeTimeFormatProto,
                      static_cast<int>(sizeof(kRelativeTimeFormatProto) / sizeof(kRelativeTimeFormatProto[0])), false});
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
