// Intl.PluralRules (ECMA-402 §16) with the CLDR en cardinal and ordinal
// rules: InitializePluralRules (§16.1.2), ResolvePlural over the formatted
// digits (§16.5.3) and ResolvePluralRange with the en plural ranges
// (§16.5.5). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <cmath>
#include <cstring>

#include "js/intl/number_format.h"

namespace web::js::intl {

namespace {

struct PluralRulesData final : Object {
  std::string locale;
  bool ordinal = false;
  std::string notation = "standard";
  DigitOptions digits;
};

JSValue pluralRulesConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, requested)) return JS_EXCEPTION;
  JSValue options = coerceOptionsToObject(ctx, argc > 1 ? argv[1] : JS_UNDEFINED);
  if (JS_IsException(options)) return options;
  auto* data = new PluralRulesData();
  std::string matcher, type;
  bool ok = getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) &&
            getStringOption(ctx, options, "type", {"cardinal", "ordinal"}, "cardinal", type) &&
            getStringOption(ctx, options, "notation", {"standard", "scientific", "engineering", "compact"},
                            "standard", data->notation) &&
            setDigitOptions(ctx, options, 0, 3, data->notation == "compact", data->digits);
  JS_FreeValue(ctx, options);
  if (!ok) {
    delete data;
    return JS_EXCEPTION;
  }
  data->ordinal = type == "ordinal";
  data->locale = resolveLocale(requested, {}).locale;
  return newInstance(ctx, newTarget, Kind::PluralRules, data);
}

PluralRulesData* thisPluralRules(JSContext* ctx, JSValueConst v, const char* method) {
  return unwrap<PluralRulesData>(ctx, v, Kind::PluralRules, method);
}

// ResolvePlural (§16.5.3): the category of the number as formatted.
const char* resolvePlural(const PluralRulesData& pr, double n) {
  if (!std::isfinite(n)) return "other";
  RawNumber raw = formatNumericToString(pr.digits, Decimal::fromDouble(n));
  std::string s = raw.integer + (raw.fraction.empty() ? "" : "." + raw.fraction);
  return pluralCategory(s, pr.ordinal);
}

JSValue pluralRulesSelect(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  PluralRulesData* pr = thisPluralRules(ctx, thisVal, "select");
  if (!pr) return JS_EXCEPTION;
  double n;
  if (JS_ToFloat64(ctx, &n, argc > 0 ? argv[0] : JS_UNDEFINED) < 0) return JS_EXCEPTION;
  return JS_NewString(ctx, resolvePlural(*pr, n));
}

// ResolvePluralRange (§16.5.5); CLDR en pluralRanges map every cardinal pair
// to "other" (ordinal ranges have no data: the end's category, as ICU).
JSValue pluralRulesSelectRange(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  PluralRulesData* pr = thisPluralRules(ctx, thisVal, "selectRange");
  if (!pr) return JS_EXCEPTION;
  JSValueConst start = argc > 0 ? argv[0] : JS_UNDEFINED;
  JSValueConst end = argc > 1 ? argv[1] : JS_UNDEFINED;
  if (JS_IsUndefined(start) || JS_IsUndefined(end)) return JS_ThrowTypeError(ctx, "start or end is undefined");
  double x, y;
  if (JS_ToFloat64(ctx, &x, start) < 0 || JS_ToFloat64(ctx, &y, end) < 0) return JS_EXCEPTION;
  if (std::isnan(x) || std::isnan(y)) return JS_ThrowRangeError(ctx, "Invalid number value");
  const char* a = resolvePlural(*pr, x);
  const char* b = resolvePlural(*pr, y);
  (void)a;
  return JS_NewString(ctx, pr->ordinal ? b : "other");
}

JSValue pluralRulesResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  PluralRulesData* pr = thisPluralRules(ctx, thisVal, "resolvedOptions");
  if (!pr) return JS_EXCEPTION;
  std::vector<std::pair<const char*, JSValue>> props;
  props.push_back({"locale", JS_NewString(ctx, pr->locale.c_str())});
  props.push_back({"type", JS_NewString(ctx, pr->ordinal ? "ordinal" : "cardinal")});
  props.push_back({"notation", JS_NewString(ctx, pr->notation.c_str())});
  appendDigitOptions(ctx, pr->digits, props, false);
  JSValue categories = JS_NewArray(ctx);
  std::vector<const char*> names = pr->ordinal ? std::vector<const char*>{"one", "two", "few", "other"}
                                               : std::vector<const char*>{"one", "other"};
  for (uint32_t i = 0; i < names.size(); ++i)
    JS_DefinePropertyValueUint32(ctx, categories, i, JS_NewString(ctx, names[i]), JS_PROP_C_W_E);
  props.push_back({"pluralCategories", categories});
  props.push_back({"roundingIncrement", JS_NewInt32(ctx, pr->digits.roundingIncrement)});
  props.push_back({"roundingMode", JS_NewString(ctx, roundingModeName(pr->digits.roundingMode))});
  props.push_back({"roundingPriority", JS_NewString(ctx, pr->digits.roundingPriority.c_str())});
  props.push_back({"trailingZeroDisplay", JS_NewString(ctx, pr->digits.stripIfInteger ? "stripIfInteger" : "auto")});
  return makeObject(ctx, std::move(props));
}

const JSCFunctionListEntry kPluralRulesProto[] = {
    JS_CFUNC_DEF("select", 1, pluralRulesSelect),
    JS_CFUNC_DEF("selectRange", 2, pluralRulesSelectRange),
    JS_CFUNC_DEF("resolvedOptions", 0, pluralRulesResolvedOptions),
};

}  // namespace

void installPluralRules(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::PluralRules, "PluralRules", pluralRulesConstructor, 0, kPluralRulesProto,
                      static_cast<int>(sizeof(kPluralRulesProto) / sizeof(kPluralRulesProto[0])), false});
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
