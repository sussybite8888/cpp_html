// Intl.Collator (ECMA-402 §10) and the comparison behind
// String.prototype.localeCompare (§19.1.1): InitializeCollator (§10.1.2)
// and a compact Unicode Collation Algorithm (UTS #10) approximating the CLDR
// root order Chrome uses: canonical decomposition (NFD), three levels
// (base letters, accents, case) plus ICU's case level, the root order of
// whitespace, punctuation, symbols, digits and scripts (Latin, Greek,
// Cyrillic, other scripts by code point, Han last), Latin expansions (æ, œ,
// ß), numeric collation (kn) and caseFirst (kf). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <algorithm>
#include <cstring>

#include "js/intl/intl_internal.h"
#include "unicode/normalize.h"
#include "unicode/properties.h"

namespace web::js::intl {

namespace {

struct CollatorConfig {
  std::string locale = "en-US";
  std::string usage = "sort";
  std::string sensitivity = "variant";
  bool ignorePunctuation = false;
  bool numeric = false;
  std::string caseFirst = "false";
};

struct CollationElement {
  uint32_t primary;
  uint16_t secondary;
  uint8_t tertiary;
  uint8_t upper;  // the case level: 1 for uppercase
};

constexpr uint16_t kCommonSecondary = 5;

// Primary weight groups (UTS #10 DUCET / CLDR root order).
constexpr uint32_t kSpaceGroup = 0x01000000, kPunctGroup = 0x02000000, kSymbolGroup = 0x03000000,
                   kCurrencyGroup = 0x04000000, kDigitGroup = 0x05000000, kLatinGroup = 0x10000000,
                   kGreekGroup = 0x11000000, kCyrillicGroup = 0x12000000, kScriptGroup = 0x20000000,
                   kHanGroup = 0x30000000, kOtherGroup = 0x40000000;

// The CLDR root order of the ASCII punctuation and symbols.
const char kAsciiOrder[] = "_-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$";
constexpr int kFirstAsciiSymbol = 26;  // '`' starts the symbols

// The DUCET order of the common combining diacritics (secondary weights).
const uint16_t kMarkOrder[] = {0x0301, 0x0300, 0x0306, 0x0302, 0x030C, 0x030A, 0x0308, 0x030B, 0x0303,
                               0x0307, 0x0338, 0x0327, 0x0328, 0x0304, 0x0309, 0x031B, 0x0323, 0x0331};
constexpr uint16_t kStrokeMark = 0x0338;

uint16_t secondaryOf(uint32_t mark) {
  for (size_t i = 0; i < sizeof(kMarkOrder) / sizeof(kMarkOrder[0]); ++i)
    if (kMarkOrder[i] == mark) return static_cast<uint16_t>(0x10 + i);
  return static_cast<uint16_t>(0x40 + (mark & 0x3FF));
}

uint32_t latinPrimary(char letter) { return kLatinGroup + static_cast<uint32_t>(letter - 'a' + 1) * 0x100; }

// Latin letters that do not decompose: a base letter plus a stroke, an
// expansion, or their own primary after a letter.
struct LatinSpecial {
  uint32_t cp;
  const char* expansion;  // lowercase letters
  uint16_t mark;          // secondary added to a one-letter expansion
  uint32_t after;         // a primary just after this letter (0: none)
};
const LatinSpecial kLatinSpecials[] = {
    {0x00E6, "ae", 0, 0},     {0x00C6, "ae", 0, 0},     {0x0153, "oe", 0, 0},     {0x0152, "oe", 0, 0},
    {0x00DF, "ss", 0, 0},     {0x1E9E, "ss", 0, 0},     {0x0133, "ij", 0, 0},     {0x0132, "ij", 0, 0},
    {0x00F8, "o", kStrokeMark, 0}, {0x00D8, "o", kStrokeMark, 0}, {0x0111, "d", kStrokeMark, 0},
    {0x0110, "d", kStrokeMark, 0}, {0x0142, "l", kStrokeMark, 0}, {0x0141, "l", kStrokeMark, 0},
    {0x0127, "h", kStrokeMark, 0}, {0x0126, "h", kStrokeMark, 0}, {0x0167, "t", kStrokeMark, 0},
    {0x0166, "t", kStrokeMark, 0}, {0x00F0, nullptr, 0, 'd'}, {0x00D0, nullptr, 0, 'd'},
    {0x0131, nullptr, 0, 'i'}, {0x014B, nullptr, 0, 'n'},  {0x014A, nullptr, 0, 'n'},
    {0x00FE, nullptr, 0, 'z'}, {0x00DE, nullptr, 0, 'z'},
};

bool isUpperCase(uint32_t cp) {
  return unicode::isUpper(cp) || unicode::generalCategory(cp) == unicode::GeneralCategory::Lt;
}

// The value of a decimal digit (General_Category Nd), or -1.
int digitValue(uint32_t cp) {
  if (cp >= '0' && cp <= '9') return static_cast<int>(cp - '0');
  if (unicode::generalCategory(cp) != unicode::GeneralCategory::Nd) return -1;
  uint32_t start = cp;
  while (start > 0 && cp - start < 64 && unicode::generalCategory(start - 1) == unicode::GeneralCategory::Nd) --start;
  return static_cast<int>((cp - start) % 10);
}

struct Builder {
  const CollatorConfig& config;
  std::vector<CollationElement>& out;

  void add(uint32_t primary, uint16_t secondary, uint8_t tertiary, bool upper) {
    out.push_back({primary, secondary, tertiary, static_cast<uint8_t>(upper)});
  }

  void addLetter(uint32_t cp) {
    bool upper = isUpperCase(cp);
    uint8_t tertiary = upper ? 1 : 0;
    uint32_t lower = unicode::toLowerSimple(cp);
    if (lower < 0x80 && lower >= 'a' && lower <= 'z') {
      add(latinPrimary(static_cast<char>(lower)), kCommonSecondary, tertiary, upper);
      return;
    }
    for (const LatinSpecial& s : kLatinSpecials) {
      if (s.cp != cp) continue;
      if (s.after) {
        add(latinPrimary(static_cast<char>(s.after)) + 0x80, kCommonSecondary, tertiary, upper);
      } else {
        size_t n = std::strlen(s.expansion);
        for (size_t i = 0; i < n; ++i) {
          // Expansions sort after the letters they expand to (tertiary).
          add(latinPrimary(s.expansion[i]), kCommonSecondary, n > 1 ? static_cast<uint8_t>(tertiary + 2) : tertiary,
              upper);
        }
        if (s.mark) add(0, secondaryOf(s.mark), 0, false);
      }
      return;
    }
    switch (unicode::script(cp)) {
      case unicode::Script::Latin: add(kLatinGroup + 0x10000 + lower, kCommonSecondary, tertiary, upper); return;
      case unicode::Script::Greek:
        // Final sigma is a tertiary variant of sigma.
        if (lower == 0x03C2) {
          add(kGreekGroup + 0x03C3, kCommonSecondary, 2, false);
          return;
        }
        add(kGreekGroup + lower, kCommonSecondary, tertiary, upper);
        return;
      case unicode::Script::Cyrillic: add(kCyrillicGroup + lower, kCommonSecondary, tertiary, upper); return;
      case unicode::Script::Han: add(kHanGroup + cp, kCommonSecondary, 0, false); return;
      default: add(kScriptGroup + lower, kCommonSecondary, tertiary, upper); return;
    }
  }

  // Appends the collation elements of the NFD string `s`.
  void build(std::u16string_view s) {
    size_t i = 0;
    auto next = [&](size_t& at) -> uint32_t {
      uint32_t c = s[at++];
      if (c >= 0xD800 && c <= 0xDBFF && at < s.size() && s[at] >= 0xDC00 && s[at] <= 0xDFFF)
        c = 0x10000 + ((c - 0xD800) << 10) + (s[at++] - 0xDC00);
      return c;
    };
    while (i < s.size()) {
      size_t start = i;
      uint32_t cp = next(i);
      int digit = digitValue(cp);
      if (digit >= 0) {
        if (!config.numeric) {
          add(kDigitGroup + 0x100 + static_cast<uint32_t>(digit), kCommonSecondary, 0, false);
          continue;
        }
        // Numeric collation (UTS #35 kn): a run of digits compares by value;
        // leading zeros are ignored.
        std::string value(1, static_cast<char>('0' + digit));
        while (i < s.size()) {
          size_t save = i;
          int d = digitValue(next(i));
          if (d < 0) {
            i = save;
            break;
          }
          value.push_back(static_cast<char>('0' + d));
        }
        size_t nz = value.find_first_not_of('0');
        value = nz == std::string::npos ? "0" : value.substr(nz);
        add(kDigitGroup + std::min<uint32_t>(static_cast<uint32_t>(value.size()), 0xFF), kCommonSecondary, 0, false);
        for (char d : value) add(kDigitGroup + 0x100 + static_cast<uint32_t>(d - '0'), kCommonSecondary, 0, false);
        continue;
      }
      if (unicode::isMark(cp)) {
        add(0, secondaryOf(cp), 0, false);
        continue;
      }
      if (unicode::isLetter(cp)) {
        addLetter(cp);
        continue;
      }
      bool space = unicode::isWhiteSpace(cp);
      if (space || unicode::isPunctuation(cp)) {
        if (config.ignorePunctuation) continue;
        if (space) {
          add(kSpaceGroup + cp, kCommonSecondary, 0, false);
        } else {
          const char* at = cp < 0x80 ? std::strchr(kAsciiOrder, static_cast<int>(cp)) : nullptr;
          add(at ? kPunctGroup + static_cast<uint32_t>(at - kAsciiOrder) : kPunctGroup + 0x100 + cp, kCommonSecondary,
              0, false);
        }
        continue;
      }
      if (unicode::isSymbol(cp)) {
        const char* at = cp < 0x80 ? std::strchr(kAsciiOrder, static_cast<int>(cp)) : nullptr;
        bool currency = unicode::generalCategory(cp) == unicode::GeneralCategory::Sc;
        uint32_t primary = at ? (cp == '$' ? kCurrencyGroup : kSymbolGroup + static_cast<uint32_t>(at - kAsciiOrder - kFirstAsciiSymbol))
                              : (currency ? kCurrencyGroup + cp : kSymbolGroup + 0x100 + cp);
        add(primary, kCommonSecondary, 0, false);
        continue;
      }
      if (unicode::isNumber(cp)) {
        add(kDigitGroup + 0x1000 + cp, kCommonSecondary, 0, false);
        continue;
      }
      // Controls, format characters and other default ignorables are
      // completely ignorable (UTS #10 §3.6); unassigned code points last.
      if (unicode::isControl(cp) || unicode::isFormat(cp) || unicode::isDefaultIgnorable(cp)) continue;
      add(kOtherGroup + cp, kCommonSecondary, 0, false);
      (void)start;
    }
  }
};

std::vector<CollationElement> collationElements(const CollatorConfig& config, const String& s) {
  std::vector<CollationElement> out;
  String nfd = unicode::isNormalized(s, unicode::NormalizationForm::NFD) ? s : unicode::normalize(s, unicode::NormalizationForm::NFD);
  Builder{config, out}.build(nfd.view());
  return out;
}

template <class Key>
int compareLevel(const std::vector<CollationElement>& a, const std::vector<CollationElement>& b, Key key) {
  size_t i = 0, j = 0;
  while (true) {
    while (i < a.size() && !key(a[i]).first) ++i;
    while (j < b.size() && !key(b[j]).first) ++j;
    if (i == a.size() || j == b.size()) return i == a.size() ? (j == b.size() ? 0 : -1) : 1;
    int va = key(a[i]).second, vb = key(b[j]).second;
    if (va != vb) return va < vb ? -1 : 1;
    ++i;
    ++j;
  }
}

// CompareStrings (§10.3.3.1) at the configured strength.
int compareStrings(const CollatorConfig& c, const String& x, const String& y) {
  std::vector<CollationElement> a = collationElements(c, x), b = collationElements(c, y);
  int r = compareLevel(a, b, [](const CollationElement& e) {
    return std::pair<bool, int>(e.primary != 0, static_cast<int>(e.primary));
  });
  if (r || c.sensitivity == "base") return r;
  bool upperFirst = c.caseFirst == "upper";
  if (c.sensitivity == "case") {
    return compareLevel(a, b, [&](const CollationElement& e) {
      return std::pair<bool, int>(e.primary != 0, upperFirst ? !e.upper : e.upper);
    });
  }
  r = compareLevel(a, b, [](const CollationElement& e) { return std::pair<bool, int>(e.secondary != 0, e.secondary); });
  if (r || c.sensitivity == "accent") return r;
  return compareLevel(a, b, [&](const CollationElement& e) {
    int t = e.tertiary;
    if (upperFirst && t < 2) t = 1 - t;
    return std::pair<bool, int>(e.primary != 0 || e.secondary != 0, t);
  });
}

struct CollatorData final : Object {
  CollatorConfig config;
};

// InitializeCollator (§10.1.2).
bool initializeCollator(JSContext* ctx, CollatorConfig& c, JSValueConst locales, JSValueConst optionsArg) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, locales, requested)) return false;
  JSValue options = coerceOptionsToObject(ctx, optionsArg);
  if (JS_IsException(options)) return false;
  std::string matcher;
  std::optional<std::string> collation;
  int numeric = -1;
  std::string caseFirst;
  bool ok = getStringOption(ctx, options, "usage", {"sort", "search"}, "sort", c.usage) &&
            getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) &&
            getAnyStringOption(ctx, options, "collation", collation);
  if (ok && collation && !isUnicodeType(*collation)) ok = thrown(JS_ThrowRangeError(ctx, "Invalid collation : %s", collation->c_str()));
  ok = ok && getBoolOption(ctx, options, "numeric", numeric) &&
       getStringOption(ctx, options, "caseFirst", {"upper", "lower", "false"}, "", caseFirst);
  if (!ok) {
    JS_FreeValue(ctx, options);
    return false;
  }
  ResolvedLocale r = resolveLocale(requested, {{"kf", caseFirst, {"false", "lower", "upper"}},
                                               {"kn", numeric < 0 ? "" : numeric ? "true" : "false", {"false", "true"}}});
  c.locale = r.locale;
  c.caseFirst = r.values["kf"];
  c.numeric = r.values["kn"] == "true";
  int ignorePunctuation = -1;
  ok = getStringOption(ctx, options, "sensitivity", {"base", "accent", "case", "variant"}, "variant", c.sensitivity) &&
       getBoolOption(ctx, options, "ignorePunctuation", ignorePunctuation);
  JS_FreeValue(ctx, options);
  c.ignorePunctuation = ignorePunctuation == 1;
  return ok;
}

JSValue collatorConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  auto* data = new CollatorData();
  if (!initializeCollator(ctx, data->config, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED)) {
    delete data;
    return JS_EXCEPTION;
  }
  return newInstance(ctx, newTarget, Kind::Collator, data);
}

CollatorData* thisCollator(JSContext* ctx, JSValueConst v, const char* method) {
  return unwrap<CollatorData>(ctx, v, Kind::Collator, method);
}

JSValue compareValues(JSContext* ctx, const CollatorConfig& c, JSValueConst a, JSValueConst b) {
  std::optional<String> x = toStringValue(ctx, a);
  if (!x) return JS_EXCEPTION;
  std::optional<String> y = toStringValue(ctx, b);
  if (!y) return JS_EXCEPTION;
  return JS_NewInt32(ctx, compareStrings(c, *x, *y));
}

JSValue boundCompare(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int, JSValueConst* data) {
  CollatorData* collator = thisCollator(ctx, data[0], "compare");
  if (!collator) return JS_EXCEPTION;
  return compareValues(ctx, collator->config, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED);
}

// get Intl.Collator.prototype.compare (§10.3.3): a bound function, cached.
JSValue collatorCompareGetter(JSContext* ctx, JSValueConst thisVal) {
  CollatorData* collator = thisCollator(ctx, thisVal, "compare");
  if (!collator) return JS_EXCEPTION;
  if (JS_IsUndefined(collator->cached)) collator->cached = JS_NewCFunctionData(ctx, boundCompare, 2, 0, 1, &thisVal);
  return JS_DupValue(ctx, collator->cached);
}

JSValue collatorResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  CollatorData* collator = thisCollator(ctx, thisVal, "resolvedOptions");
  if (!collator) return JS_EXCEPTION;
  const CollatorConfig& c = collator->config;
  return makeObject(ctx, {{"locale", JS_NewString(ctx, c.locale.c_str())},
                          {"usage", JS_NewString(ctx, c.usage.c_str())},
                          {"sensitivity", JS_NewString(ctx, c.sensitivity.c_str())},
                          {"ignorePunctuation", JS_NewBool(ctx, c.ignorePunctuation)},
                          {"collation", JS_NewString(ctx, "default")},
                          {"numeric", JS_NewBool(ctx, c.numeric)},
                          {"caseFirst", JS_NewString(ctx, c.caseFirst.c_str())}});
}

const JSCFunctionListEntry kCollatorProto[] = {
    JS_CGETSET_DEF("compare", collatorCompareGetter, nullptr),
    JS_CFUNC_DEF("resolvedOptions", 0, collatorResolvedOptions),
};

}  // namespace

void installCollator(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::Collator, "Collator", collatorConstructor, 0, kCollatorProto,
                      static_cast<int>(sizeof(kCollatorProto) / sizeof(kCollatorProto[0])), true});
}

// String.prototype.localeCompare (§19.1.1): a = this, b = that.
JSValue collatorCompareStrings(JSContext* ctx, JSValueConst a, JSValueConst b, JSValueConst locales,
                               JSValueConst options) {
  if (JS_IsUndefined(locales) && JS_IsUndefined(options)) {
    static const CollatorConfig kDefault;
    return compareValues(ctx, kDefault, a, b);
  }
  CollatorConfig c;
  if (!initializeCollator(ctx, c, locales, options)) return JS_EXCEPTION;
  return compareValues(ctx, c, a, b);
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
