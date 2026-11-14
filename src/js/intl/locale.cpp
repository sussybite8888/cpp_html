// Language tags and Intl.Locale: IsStructurallyValidLanguageTag and
// CanonicalizeUnicodeLocaleId (ECMA-402 §6.2, UTS #35 §3.2 and §3.2.1),
// CanonicalizeLocaleList, ResolveLocale and SupportedLocales (§9.2.1,
// §9.2.7, §9.2.10), Intl.Locale (§14), Intl.supportedValuesOf (§8.3.2).
// The available locales are "en" and every "en-*" tag; all of them use the
// en-US data, and other languages resolve to the default locale "en-US"
// (documented deviation, ARCHITECTURE.md §19). Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <algorithm>
#include <cstring>
#include <set>

#include "js/intl/intl_internal.h"
#include "js/intl/time_zone.h"

namespace web::js::intl {

namespace {

bool isAlnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }

std::vector<std::string> splitSubtags(std::string_view tag) {
  std::vector<std::string> out;
  size_t start = 0;
  while (true) {
    size_t dash = tag.find('-', start);
    out.emplace_back(tag.substr(start, dash == std::string_view::npos ? std::string_view::npos : dash - start));
    if (dash == std::string_view::npos) break;
    start = dash + 1;
  }
  return out;
}

bool isLanguageSubtag(const std::string& s) {
  return isAsciiAlpha(s) && ((s.size() >= 2 && s.size() <= 3) || (s.size() >= 5 && s.size() <= 8));
}
bool isScriptSubtag(const std::string& s) { return s.size() == 4 && isAsciiAlpha(s); }
bool isRegionSubtag(const std::string& s) {
  return (s.size() == 2 && isAsciiAlpha(s)) || (s.size() == 3 && isAsciiDigits(s));
}
bool isVariantSubtag(const std::string& s) {
  if (!isAsciiAlnum(s)) return false;
  return (s.size() >= 5 && s.size() <= 8) || (s.size() == 4 && s[0] >= '0' && s[0] <= '9');
}

std::string titleCase(const std::string& s) {
  std::string out = asciiLower(s);
  if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 32);
  return out;
}

// unicode_language_id = unicode_language_subtag (sep script)? (sep region)?
// (sep variant)* (UTS #35 §3.2), starting at parts[i].
bool parseLanguageId(const std::vector<std::string>& parts, size_t& i, LanguageTag& out) {
  if (i >= parts.size() || !isLanguageSubtag(parts[i])) return false;
  out.language = asciiLower(parts[i++]);
  if (i < parts.size() && isScriptSubtag(parts[i])) out.script = titleCase(parts[i++]);
  if (i < parts.size() && isRegionSubtag(parts[i])) out.region = asciiUpper(parts[i++]);
  while (i < parts.size() && isVariantSubtag(parts[i])) {
    std::string v = asciiLower(parts[i++]);
    if (std::find(out.variants.begin(), out.variants.end(), v) != out.variants.end()) return false;
    out.variants.push_back(v);
  }
  return true;
}

// Language aliases of CLDR supplementalMetadata that ICU applies (the common
// deprecated ISO 639 codes).
struct Alias {
  const char* from;
  const char* to;
};
const Alias kLanguageAliases[] = {{"iw", "he"},  {"in", "id"},  {"ji", "yi"},  {"jw", "jv"},  {"mo", "ro"},
                                  {"cmn", "zh"}, {"aju", "jrb"}, {"tl", "fil"}, {"swc", "sw"}, {"arb", "ar"}};
const Alias kRegionAliases[] = {{"BU", "MM"}, {"DD", "DE"}, {"FX", "FR"}, {"TP", "TL"}, {"YD", "YE"}, {"ZR", "CD"}};

}  // namespace

std::optional<LanguageTag> parseLanguageTag(std::string_view tag) {
  if (tag.empty() || tag.size() > 1024) return std::nullopt;
  for (char c : tag)
    if (!isAlnum(c) && c != '-') return std::nullopt;
  std::vector<std::string> parts = splitSubtags(tag);
  for (const std::string& p : parts)
    if (p.empty() || p.size() > 8) return std::nullopt;
  LanguageTag out;
  size_t i = 0;
  if (!parseLanguageId(parts, i, out)) return std::nullopt;
  std::set<char> singletons;
  while (i < parts.size()) {
    const std::string& s = parts[i];
    if (s.size() != 1) return std::nullopt;
    char single = static_cast<char>(asciiLower(s)[0]);
    ++i;
    if (single == 'x') {
      if (i >= parts.size()) return std::nullopt;
      std::string pu = "x";
      for (; i < parts.size(); ++i) pu += "-" + asciiLower(parts[i]);
      out.privateUse = pu;
      break;
    }
    if (!singletons.insert(single).second) return std::nullopt;
    if (single == 'u') {
      size_t first = i;
      while (i < parts.size() && parts[i].size() >= 3) out.unicodeAttributes.push_back(asciiLower(parts[i++]));
      while (i < parts.size() && parts[i].size() == 2) {
        std::string key = asciiLower(parts[i++]);
        if (!(key[1] >= 'a' && key[1] <= 'z')) return std::nullopt;
        std::string type;
        while (i < parts.size() && parts[i].size() >= 3) type += (type.empty() ? "" : "-") + asciiLower(parts[i++]);
        bool dup = false;
        for (auto& kv : out.keywords) dup = dup || kv.first == key;
        if (!dup) out.keywords.emplace_back(key, type);  // the first of duplicated keys wins (UTS #35 §3.2.1)
      }
      if (i == first) return std::nullopt;
    } else if (single == 't') {
      std::string ext = "t";
      size_t first = i;
      if (i < parts.size() && isLanguageSubtag(parts[i])) {
        LanguageTag tlang;
        if (!parseLanguageId(parts, i, tlang)) return std::nullopt;
        ext += "-" + asciiLower(tlang.baseName());
      }
      while (i < parts.size() && parts[i].size() == 2 && isAsciiAlpha(parts[i].substr(0, 1)) &&
             parts[i][1] >= '0' && parts[i][1] <= '9') {
        ext += "-" + asciiLower(parts[i++]);
        size_t values = 0;
        while (i < parts.size() && parts[i].size() >= 3) {
          ext += "-" + asciiLower(parts[i++]);
          ++values;
        }
        if (!values) return std::nullopt;
      }
      if (i == first) return std::nullopt;
      out.otherExtensions.push_back(ext);
    } else {
      std::string ext(1, single);
      size_t first = i;
      while (i < parts.size() && parts[i].size() >= 2) ext += "-" + asciiLower(parts[i++]);
      if (i == first) return std::nullopt;
      out.otherExtensions.push_back(ext);
    }
  }
  canonicalizeTag(out);
  return out;
}

// CanonicalizeUnicodeLocaleId (§6.2.2): aliases, variant order, sorted
// extensions and keywords, and "true" keyword values dropped.
void canonicalizeTag(LanguageTag& tag) {
  for (const Alias& a : kLanguageAliases)
    if (tag.language == a.from) tag.language = a.to;
  if (tag.language == "sh") {
    tag.language = "sr";
    if (tag.script.empty()) tag.script = "Latn";
  }
  for (const Alias& a : kRegionAliases)
    if (tag.region == a.from) tag.region = a.to;
  std::sort(tag.variants.begin(), tag.variants.end());
  std::sort(tag.unicodeAttributes.begin(), tag.unicodeAttributes.end());
  tag.unicodeAttributes.erase(std::unique(tag.unicodeAttributes.begin(), tag.unicodeAttributes.end()),
                              tag.unicodeAttributes.end());
  std::stable_sort(tag.keywords.begin(), tag.keywords.end(),
                   [](const auto& a, const auto& b) { return a.first < b.first; });
  for (auto& kv : tag.keywords)
    if (kv.second == "true") kv.second.clear();
  std::sort(tag.otherExtensions.begin(), tag.otherExtensions.end());
}

std::string LanguageTag::baseName() const {
  std::string out = language;
  if (!script.empty()) out += "-" + script;
  if (!region.empty()) out += "-" + region;
  for (const std::string& v : variants) out += "-" + v;
  return out;
}

std::string LanguageTag::toString() const {
  std::vector<std::string> exts = otherExtensions;
  if (!unicodeAttributes.empty() || !keywords.empty()) {
    std::string u = "u";
    for (const std::string& a : unicodeAttributes) u += "-" + a;
    for (const auto& kv : keywords) u += "-" + kv.first + (kv.second.empty() ? "" : "-" + kv.second);
    exts.push_back(u);
  }
  std::sort(exts.begin(), exts.end());
  std::string out = baseName();
  for (const std::string& e : exts) out += "-" + e;
  if (!privateUse.empty()) out += "-" + privateUse;
  return out;
}

const std::string* LanguageTag::keyword(std::string_view key) const {
  for (const auto& kv : keywords)
    if (kv.first == key) return &kv.second;
  return nullptr;
}

void LanguageTag::setKeyword(const std::string& key, const std::string& value) {
  for (auto it = keywords.begin(); it != keywords.end(); ++it) {
    if (it->first == key) {
      it->second = value;
      return;
    }
  }
  keywords.emplace_back(key, value);
  canonicalizeTag(*this);
}

bool isUnicodeType(std::string_view value) {
  if (value.empty()) return false;
  for (const std::string& p : splitSubtags(value))
    if (p.size() < 3 || p.size() > 8 || !isAsciiAlnum(p)) return false;
  return true;
}

std::string defaultLocale() { return "en-US"; }

bool isAvailableLocale(const std::string& tag) { return tag == "en" || tag.rfind("en-", 0) == 0; }

// CanonicalizeLocaleList (§9.2.1).
bool canonicalizeLocaleList(JSContext* ctx, JSValueConst locales, std::vector<std::string>& out) {
  out.clear();
  if (JS_IsUndefined(locales)) return true;
  JSValue o;
  bool single = JS_IsString(locales) || localeObjectTag(ctx, locales).has_value();
  if (single) {
    o = JS_NewArray(ctx);
    JS_DefinePropertyValueUint32(ctx, o, 0, JS_DupValue(ctx, locales), JS_PROP_C_W_E);
  } else {
    o = JS_ToObject(ctx, locales);
    if (JS_IsException(o)) return false;
  }
  int64_t len = 0;
  if (JS_GetLength(ctx, o, &len) < 0) {
    JS_FreeValue(ctx, o);
    return false;
  }
  // A hostile array-like ({length: 1e15}) must not hang the engine thread:
  // only the first 2^20 indices are read (Chrome would walk them all).
  len = std::min<int64_t>(len, int64_t{1} << 20);
  bool ok = true;
  for (int64_t k = 0; k < len && ok; ++k) {
    JSValue kValue = JS_UNDEFINED;
    JSAtom atom = JS_NewAtomUInt32(ctx, static_cast<uint32_t>(k));
    int present = JS_HasProperty(ctx, o, atom);
    if (present < 0) {
      JS_FreeAtom(ctx, atom);
      ok = false;
      break;
    }
    if (present) {
      kValue = JS_GetProperty(ctx, o, atom);
      JS_FreeAtom(ctx, atom);
      if (JS_IsException(kValue)) {
        ok = false;
        break;
      }
      if (!JS_IsString(kValue) && !JS_IsObject(kValue)) {
        JS_FreeValue(ctx, kValue);
        JS_ThrowTypeError(ctx, "Language ID should be string or object.");
        ok = false;
        break;
      }
      std::string tag;
      if (auto fromLocale = localeObjectTag(ctx, kValue)) {
        tag = *fromLocale;
      } else if (!toUtf8Checked(ctx, kValue, tag)) {
        JS_FreeValue(ctx, kValue);
        ok = false;
        break;
      }
      JS_FreeValue(ctx, kValue);
      std::optional<LanguageTag> parsed = parseLanguageTag(tag);
      if (!parsed) {
        JS_ThrowRangeError(ctx, "Incorrect locale information provided");
        ok = false;
        break;
      }
      std::string canonical = parsed->toString();
      if (std::find(out.begin(), out.end(), canonical) == out.end()) out.push_back(canonical);
    } else {
      JS_FreeAtom(ctx, atom);
    }
  }
  JS_FreeValue(ctx, o);
  return ok;
}

// ResolveLocale (§9.2.7) with a lookup matcher over the en-only available set.
ResolvedLocale resolveLocale(const std::vector<std::string>& requested, const std::vector<ExtensionKey>& keys) {
  ResolvedLocale r;
  r.dataLocale = "en";
  std::optional<LanguageTag> found;
  for (const std::string& req : requested) {
    std::optional<LanguageTag> t = parseLanguageTag(req);
    if (t && t->language == "en") {
      found = t;
      break;
    }
  }
  LanguageTag base;
  if (found) {
    base.language = found->language;
    base.script = found->script;
    base.region = found->region;
    base.variants = found->variants;
  } else {
    base = *parseLanguageTag(defaultLocale());
  }
  for (const ExtensionKey& key : keys) {
    std::string value = key.supported.empty() ? std::string() : key.supported.front();
    std::string addition;
    if (found) {
      if (const std::string* kw = found->keyword(key.key)) {
        std::string requestedValue = kw->empty() ? "true" : *kw;
        if (std::find(key.supported.begin(), key.supported.end(), requestedValue) != key.supported.end()) {
          value = requestedValue;
          addition = requestedValue;
          base.keywords.emplace_back(key.key, requestedValue);
        }
      }
    }
    if (!key.option.empty() && key.option != value &&
        std::find(key.supported.begin(), key.supported.end(), key.option) != key.supported.end()) {
      value = key.option;
      for (auto it = base.keywords.begin(); it != base.keywords.end(); ++it) {
        if (it->first == key.key) {
          base.keywords.erase(it);
          break;
        }
      }
    }
    r.values[key.key] = value;
  }
  canonicalizeTag(base);
  r.locale = base.toString();
  return r;
}

// SupportedLocales (§9.2.10).
JSValue supportedLocalesOf(JSContext* ctx, JSValueConst locales, JSValueConst options) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, locales, requested)) return JS_EXCEPTION;
  JSValue opts = coerceOptionsToObject(ctx, options);
  if (JS_IsException(opts)) return opts;
  std::string matcher;
  bool ok = getStringOption(ctx, opts, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher);
  JS_FreeValue(ctx, opts);
  if (!ok) return JS_EXCEPTION;
  JSValue array = JS_NewArray(ctx);
  uint32_t n = 0;
  for (const std::string& tag : requested) {
    std::optional<LanguageTag> t = parseLanguageTag(tag);
    if (t && t->language == "en") JS_DefinePropertyValueUint32(ctx, array, n++, JS_NewString(ctx, tag.c_str()), JS_PROP_C_W_E);
  }
  return array;
}

// --- Intl.Locale (§14) ----------------------------------------------------------------------

namespace {

struct LocaleData final : Object {
  LanguageTag tag;
};

// Likely subtags (UTS #35 §4.3, CLDR likelySubtags.xml) for the common
// languages; the lookup order is language-region, language-script,
// language, und.
struct Likely {
  const char* from;
  const char* to;
};
const Likely kLikely[] = {
    {"af", "af-Latn-ZA"}, {"am", "am-Ethi-ET"}, {"ar", "ar-Arab-EG"}, {"az", "az-Latn-AZ"}, {"be", "be-Cyrl-BY"},
    {"bg", "bg-Cyrl-BG"}, {"bn", "bn-Beng-BD"}, {"bs", "bs-Latn-BA"}, {"ca", "ca-Latn-ES"}, {"cs", "cs-Latn-CZ"},
    {"cy", "cy-Latn-GB"}, {"da", "da-Latn-DK"}, {"de", "de-Latn-DE"}, {"el", "el-Grek-GR"}, {"en", "en-Latn-US"},
    {"es", "es-Latn-ES"}, {"et", "et-Latn-EE"}, {"eu", "eu-Latn-ES"}, {"fa", "fa-Arab-IR"}, {"fi", "fi-Latn-FI"},
    {"fil", "fil-Latn-PH"}, {"fr", "fr-Latn-FR"}, {"ga", "ga-Latn-IE"}, {"gl", "gl-Latn-ES"}, {"gu", "gu-Gujr-IN"},
    {"he", "he-Hebr-IL"}, {"hi", "hi-Deva-IN"}, {"hr", "hr-Latn-HR"}, {"hu", "hu-Latn-HU"}, {"hy", "hy-Armn-AM"},
    {"id", "id-Latn-ID"}, {"is", "is-Latn-IS"}, {"it", "it-Latn-IT"}, {"ja", "ja-Jpan-JP"}, {"ka", "ka-Geor-GE"},
    {"kk", "kk-Cyrl-KZ"}, {"km", "km-Khmr-KH"}, {"kn", "kn-Knda-IN"}, {"ko", "ko-Kore-KR"}, {"lo", "lo-Laoo-LA"},
    {"lt", "lt-Latn-LT"}, {"lv", "lv-Latn-LV"}, {"mk", "mk-Cyrl-MK"}, {"ml", "ml-Mlym-IN"}, {"mn", "mn-Cyrl-MN"},
    {"mr", "mr-Deva-IN"}, {"ms", "ms-Latn-MY"}, {"my", "my-Mymr-MM"}, {"nb", "nb-Latn-NO"}, {"ne", "ne-Deva-NP"},
    {"nl", "nl-Latn-NL"}, {"no", "no-Latn-NO"}, {"pa", "pa-Guru-IN"}, {"pl", "pl-Latn-PL"}, {"pt", "pt-Latn-BR"},
    {"ro", "ro-Latn-RO"}, {"ru", "ru-Cyrl-RU"}, {"si", "si-Sinh-LK"}, {"sk", "sk-Latn-SK"}, {"sl", "sl-Latn-SI"},
    {"sq", "sq-Latn-AL"}, {"sr", "sr-Cyrl-RS"}, {"sv", "sv-Latn-SE"}, {"sw", "sw-Latn-TZ"}, {"ta", "ta-Taml-IN"},
    {"te", "te-Telu-IN"}, {"th", "th-Thai-TH"}, {"tr", "tr-Latn-TR"}, {"uk", "uk-Cyrl-UA"}, {"ur", "ur-Arab-PK"},
    {"uz", "uz-Latn-UZ"}, {"vi", "vi-Latn-VN"}, {"yue", "yue-Hant-HK"}, {"zh", "zh-Hans-CN"}, {"zu", "zu-Latn-ZA"},
    {"zh-HK", "zh-Hant-HK"}, {"zh-MO", "zh-Hant-MO"}, {"zh-TW", "zh-Hant-TW"}, {"zh-Hant", "zh-Hant-TW"},
    {"sr-ME", "sr-Latn-ME"}, {"sr-Latn", "sr-Latn-RS"}, {"pa-PK", "pa-Arab-PK"}, {"und", "en-Latn-US"},
};

const char* likelyFor(const std::string& key) {
  for (const Likely& l : kLikely)
    if (key == l.from) return l.to;
  return nullptr;
}

// AddLikelySubtags (UTS #35 §4.3 "Add Likely Subtags").
LanguageTag maximize(const LanguageTag& in) {
  LanguageTag out = in;
  const char* hit = nullptr;
  if (!in.region.empty()) hit = likelyFor(in.language + "-" + in.region);
  if (!hit && !in.script.empty()) hit = likelyFor(in.language + "-" + in.script);
  if (!hit) hit = likelyFor(in.language);
  if (!hit) return out;
  std::optional<LanguageTag> l = parseLanguageTag(hit);
  if (!l) return out;
  if (out.language == "und") out.language = l->language;
  if (out.script.empty()) out.script = l->script;
  if (out.region.empty()) out.region = l->region;
  return out;
}

// RemoveLikelySubtags (UTS #35 §4.3 "Remove Likely Subtags", favoring region).
LanguageTag minimize(const LanguageTag& in) {
  LanguageTag max = maximize(in);
  LanguageTag out = in;
  auto same = [&](const LanguageTag& trial) {
    LanguageTag m = maximize(trial);
    return m.language == max.language && m.script == max.script && m.region == max.region;
  };
  LanguageTag trial;
  trial.language = max.language;
  bool done = false;
  for (int step = 0; step < 3 && !done; ++step) {
    LanguageTag t = trial;
    if (step == 1) t.region = max.region;
    if (step == 2) t.script = max.script;
    if (same(t)) {
      out.language = t.language;
      out.script = t.script;
      out.region = t.region;
      done = true;
    }
  }
  if (!done) {
    out.language = max.language;
    out.script = max.script;
    out.region = max.region;
  }
  return out;
}

JSValue newLocaleObject(JSContext* ctx, JSValueConst newTarget, LanguageTag tag) {
  auto* data = new LocaleData();
  data->tag = std::move(tag);
  return newInstance(ctx, newTarget, Kind::Locale, data);
}

// The "keyword" options of the Locale constructor (§14.1.1 steps 13-29).
struct KeywordOption {
  const char* option;
  const char* key;
  bool boolean;
  std::initializer_list<const char*> values;
};

// Intl.Locale(tag [, options]) (§14.1.1).
JSValue localeConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  JSValueConst tagArg = argc > 0 ? argv[0] : JS_UNDEFINED;
  if (!JS_IsString(tagArg) && !JS_IsObject(tagArg)) return JS_ThrowTypeError(ctx, "First argument to Intl.Locale constructor can't be empty or missing");
  std::string tagString;
  if (auto fromLocale = localeObjectTag(ctx, tagArg)) {
    tagString = *fromLocale;
  } else if (!toUtf8Checked(ctx, tagArg, tagString)) {
    return JS_EXCEPTION;
  }
  JSValue opts = coerceOptionsToObject(ctx, argc > 1 ? argv[1] : JS_UNDEFINED);
  if (JS_IsException(opts)) return opts;
  std::optional<LanguageTag> tag = parseLanguageTag(tagString);
  if (!tag) {
    JS_FreeValue(ctx, opts);
    return JS_ThrowRangeError(ctx, "Incorrect locale information provided");
  }
  // ApplyOptionsToTag (§14.1.2).
  std::optional<std::string> language, script, region;
  bool ok = getAnyStringOption(ctx, opts, "language", language);
  if (ok && language && (!isLanguageSubtag(*language))) ok = thrown(JS_ThrowRangeError(ctx, "Incorrect locale information provided"));
  ok = ok && getAnyStringOption(ctx, opts, "script", script);
  if (ok && script && !isScriptSubtag(*script)) ok = thrown(JS_ThrowRangeError(ctx, "Incorrect locale information provided"));
  ok = ok && getAnyStringOption(ctx, opts, "region", region);
  if (ok && region && !isRegionSubtag(*region)) ok = thrown(JS_ThrowRangeError(ctx, "Incorrect locale information provided"));
  if (ok) {
    if (language) tag->language = asciiLower(*language);
    if (script) tag->script = titleCase(*script);
    if (region) tag->region = asciiUpper(*region);
  }
  static const KeywordOption kKeywords[] = {
      {"calendar", "ca", false, {}},
      {"collation", "co", false, {}},
      {"firstDayOfWeek", "fw", false, {}},
      {"hourCycle", "hc", false, {"h11", "h12", "h23", "h24"}},
      {"caseFirst", "kf", false, {"upper", "lower", "false"}},
      {"numeric", "kn", true, {}},
      {"numberingSystem", "nu", false, {}},
  };
  for (const KeywordOption& k : kKeywords) {
    if (!ok) break;
    std::string value;
    if (k.boolean) {
      int b = -1;
      ok = getBoolOption(ctx, opts, k.option, b);
      if (b < 0) continue;
      value = b ? "true" : "false";
    } else {
      std::optional<std::string> v;
      ok = getAnyStringOption(ctx, opts, k.option, v);
      if (!ok || !v) continue;
      value = *v;
      if (k.values.size()) {
        bool known = false;
        for (const char* allowed : k.values) known = known || value == allowed;
        if (!known) ok = thrown(JS_ThrowRangeError(ctx, "Value %s out of range for Intl.Locale options property %s", value.c_str(), k.option));
      } else if (!isUnicodeType(value)) {
        ok = thrown(JS_ThrowRangeError(ctx, "Incorrect locale information provided"));
      }
      // firstDayOfWeek accepts weekday names (§14.1.1 WeekdayToString).
      static const char* const kDays[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
      if (ok && std::strcmp(k.key, "fw") == 0 && value.size() == 1 && value[0] >= '0' && value[0] <= '7')
        value = kDays[(value[0] - '0' + 6) % 7];
    }
    if (ok) tag->setKeyword(k.key, asciiLower(value == "true" ? "" : value));
  }
  JS_FreeValue(ctx, opts);
  if (!ok) return JS_EXCEPTION;
  canonicalizeTag(*tag);
  return newLocaleObject(ctx, newTarget, std::move(*tag));
}

LocaleData* thisLocale(JSContext* ctx, JSValueConst v, const char* method) {
  return unwrap<LocaleData>(ctx, v, Kind::Locale, method);
}

JSValue localeToString(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  LocaleData* l = thisLocale(ctx, thisVal, "toString");
  return l ? JS_NewString(ctx, l->tag.toString().c_str()) : JS_EXCEPTION;
}

JSValue localeMaximize(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  LocaleData* l = thisLocale(ctx, thisVal, "maximize");
  return l ? newLocaleObject(ctx, JS_UNDEFINED, maximize(l->tag)) : JS_EXCEPTION;
}

JSValue localeMinimize(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  LocaleData* l = thisLocale(ctx, thisVal, "minimize");
  return l ? newLocaleObject(ctx, JS_UNDEFINED, minimize(l->tag)) : JS_EXCEPTION;
}

enum LocaleGetter { kBaseName, kCalendar, kCaseFirst, kCollation, kHourCycle, kNumeric, kNumberingSystem, kLanguage, kScript, kRegion, kFirstDayOfWeek };

JSValue localeGetter(JSContext* ctx, JSValueConst thisVal, int magic) {
  LocaleData* l = thisLocale(ctx, thisVal, "getter");
  if (!l) return JS_EXCEPTION;
  const LanguageTag& t = l->tag;
  auto keyword = [&](const char* key) -> JSValue {
    const std::string* v = t.keyword(key);
    if (!v) return JS_UNDEFINED;
    return JS_NewString(ctx, v->empty() ? "true" : v->c_str());
  };
  auto optional = [&](const std::string& s) -> JSValue { return s.empty() ? JS_UNDEFINED : JS_NewString(ctx, s.c_str()); };
  switch (magic) {
    case kBaseName: return JS_NewString(ctx, t.baseName().c_str());
    case kCalendar: return keyword("ca");
    case kCaseFirst: return keyword("kf");
    case kCollation: return keyword("co");
    case kHourCycle: return keyword("hc");
    case kNumeric: {
      const std::string* v = t.keyword("kn");
      return JS_NewBool(ctx, v && (v->empty() || *v == "true"));
    }
    case kNumberingSystem: return keyword("nu");
    case kLanguage: return JS_NewString(ctx, t.language.c_str());
    case kScript: return optional(t.script);
    case kRegion: return optional(t.region);
    case kFirstDayOfWeek: return keyword("fw");
  }
  return JS_UNDEFINED;
}

JSValue stringArray(JSContext* ctx, std::initializer_list<std::string> values) {
  JSValue a = JS_NewArray(ctx);
  uint32_t i = 0;
  for (const std::string& v : values) JS_DefinePropertyValueUint32(ctx, a, i++, JS_NewString(ctx, v.c_str()), JS_PROP_C_W_E);
  return a;
}

// Sunday-first regions (CLDR weekData firstDay "sun"), for getWeekInfo.
bool sundayFirst(const std::string& region) {
  static const char* const kSun[] = {"AG", "AS", "BR", "BS", "BT", "BW", "BZ", "CA", "CO", "DM", "DO", "ET", "GT",
                                     "GU", "HK", "HN", "ID", "IL", "IN", "JM", "JP", "KE", "KH", "KR", "LA", "MH",
                                     "MM", "MO", "MT", "MX", "MZ", "NI", "NP", "PA", "PE", "PH", "PK", "PR", "PT",
                                     "PY", "SA", "SG", "SV", "TH", "TT", "TW", "UM", "US", "VE", "VI", "WS", "YE",
                                     "ZA", "ZW"};
  for (const char* r : kSun)
    if (region == r) return true;
  return false;
}

// Intl.Locale.prototype.getX() info functions (Intl Locale Info proposal,
// stage 3, shipped by Chrome).
enum LocaleInfo { kCalendars, kCollations, kHourCycles, kNumberingSystems, kTimeZones, kTextInfo, kWeekInfo };

JSValue localeInfo(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*, int magic) {
  LocaleData* l = thisLocale(ctx, thisVal, "getInfo");
  if (!l) return JS_EXCEPTION;
  LanguageTag max = maximize(l->tag);
  auto pick = [&](const char* key, const char* fallback) {
    const std::string* v = l->tag.keyword(key);
    return v && !v->empty() ? *v : std::string(fallback);
  };
  switch (magic) {
    case kCalendars: return stringArray(ctx, {pick("ca", "gregory")});
    case kCollations: return stringArray(ctx, {pick("co", "emoji"), "eor"});
    case kHourCycles: return stringArray(ctx, {pick("hc", max.language == "en" && max.region == "US" ? "h12" : "h23")});
    case kNumberingSystems: return stringArray(ctx, {pick("nu", "latn")});
    case kTimeZones: {
      if (l->tag.region.empty()) return JS_UNDEFINED;
      JSValue a = JS_NewArray(ctx);
      uint32_t i = 0;
      for (const std::string& z : timeZonesForRegion(l->tag.region))
        JS_DefinePropertyValueUint32(ctx, a, i++, JS_NewString(ctx, z.c_str()), JS_PROP_C_W_E);
      return a;
    }
    case kTextInfo: {
      bool rtl = max.script == "Arab" || max.script == "Hebr" || max.script == "Thaa" || max.script == "Syrc";
      return makeObject(ctx, {{"direction", JS_NewString(ctx, rtl ? "rtl" : "ltr")}});
    }
    case kWeekInfo: {
      int firstDay = sundayFirst(max.region) ? 7 : 1;
      if (const std::string* fw = l->tag.keyword("fw")) {
        static const char* const kDays[] = {"mon", "tue", "wed", "thu", "fri", "sat", "sun"};
        for (int d = 0; d < 7; ++d)
          if (*fw == kDays[d]) firstDay = d + 1;
      }
      JSValue weekend = JS_NewArray(ctx);
      JS_DefinePropertyValueUint32(ctx, weekend, 0, JS_NewInt32(ctx, 6), JS_PROP_C_W_E);
      JS_DefinePropertyValueUint32(ctx, weekend, 1, JS_NewInt32(ctx, 7), JS_PROP_C_W_E);
      return makeObject(ctx, {{"firstDay", JS_NewInt32(ctx, firstDay)}, {"weekend", weekend}});
    }
  }
  return JS_UNDEFINED;
}

const JSCFunctionListEntry kLocaleProto[] = {
    JS_CFUNC_DEF("maximize", 0, localeMaximize),
    JS_CFUNC_DEF("minimize", 0, localeMinimize),
    JS_CFUNC_DEF("toString", 0, localeToString),
    JS_CFUNC_DEF("toJSON", 0, localeToString),
    JS_CFUNC_MAGIC_DEF("getCalendars", 0, localeInfo, kCalendars),
    JS_CFUNC_MAGIC_DEF("getCollations", 0, localeInfo, kCollations),
    JS_CFUNC_MAGIC_DEF("getHourCycles", 0, localeInfo, kHourCycles),
    JS_CFUNC_MAGIC_DEF("getNumberingSystems", 0, localeInfo, kNumberingSystems),
    JS_CFUNC_MAGIC_DEF("getTimeZones", 0, localeInfo, kTimeZones),
    JS_CFUNC_MAGIC_DEF("getTextInfo", 0, localeInfo, kTextInfo),
    JS_CFUNC_MAGIC_DEF("getWeekInfo", 0, localeInfo, kWeekInfo),
    JS_CGETSET_MAGIC_DEF("baseName", localeGetter, nullptr, kBaseName),
    JS_CGETSET_MAGIC_DEF("calendar", localeGetter, nullptr, kCalendar),
    JS_CGETSET_MAGIC_DEF("caseFirst", localeGetter, nullptr, kCaseFirst),
    JS_CGETSET_MAGIC_DEF("collation", localeGetter, nullptr, kCollation),
    JS_CGETSET_MAGIC_DEF("firstDayOfWeek", localeGetter, nullptr, kFirstDayOfWeek),
    JS_CGETSET_MAGIC_DEF("hourCycle", localeGetter, nullptr, kHourCycle),
    JS_CGETSET_MAGIC_DEF("numeric", localeGetter, nullptr, kNumeric),
    JS_CGETSET_MAGIC_DEF("numberingSystem", localeGetter, nullptr, kNumberingSystem),
    JS_CGETSET_MAGIC_DEF("language", localeGetter, nullptr, kLanguage),
    JS_CGETSET_MAGIC_DEF("script", localeGetter, nullptr, kScript),
    JS_CGETSET_MAGIC_DEF("region", localeGetter, nullptr, kRegion),
};

}  // namespace

std::optional<std::string> localeObjectTag(JSContext* ctx, JSValueConst value) {
  if (!JS_IsObject(value)) return std::nullopt;
  JSClassID id = classId(ctx, Kind::Locale);
  if (JS_GetClassID(value) != id) return std::nullopt;
  auto* data = static_cast<LocaleData*>(JS_GetOpaque(value, id));
  if (!data) return std::nullopt;
  return data->tag.toString();
}

void installLocale(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::Locale, "Locale", localeConstructor, 1, kLocaleProto,
                      static_cast<int>(sizeof(kLocaleProto) / sizeof(kLocaleProto[0])), false});
}

// Intl.supportedValuesOf(key) (§8.3.2): the values this implementation
// supports, sorted.
JSValue supportedValuesOf(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  std::string key;
  if (!toUtf8Checked(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, key)) return JS_EXCEPTION;
  std::vector<std::string> values;
  if (key == "calendar") {
    values = {"gregory", "iso8601"};
  } else if (key == "collation") {
    values = {"emoji", "eor"};
  } else if (key == "currency") {
    values = knownCurrencies();
  } else if (key == "numberingSystem") {
    values = {"latn"};
  } else if (key == "timeZone") {
    values = availableTimeZones();
  } else if (key == "unit") {
    for (int i = 0; i < kSanctionedUnitCount; ++i) values.emplace_back(kSanctionedUnits[i]);
  } else {
    return JS_ThrowRangeError(ctx, "Invalid key : %s", key.c_str());
  }
  std::sort(values.begin(), values.end());
  JSValue a = JS_NewArray(ctx);
  for (uint32_t i = 0; i < values.size(); ++i)
    JS_DefinePropertyValueUint32(ctx, a, i, JS_NewString(ctx, values[i].c_str()), JS_PROP_C_W_E);
  return a;
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
