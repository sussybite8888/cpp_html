// Shared machinery of the Intl subset (src/js/intl): instance classes, the
// option readers of ECMA-402 §9.2, locale negotiation and formatted parts.
// Internal to src/js/intl.
#pragma once

#if CPP_HTML_ENABLE_JS

#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "js/quickjs_interop.h"

namespace web::js::intl {

// --- instance classes -------------------------------------------------------------------

enum class Kind : uint8_t {
  Collator,
  DateTimeFormat,
  DisplayNames,
  ListFormat,
  Locale,
  NumberFormat,
  PluralRules,
  RelativeTimeFormat,
  Segmenter,
  Segments,
  SegmentIterator,
  Count
};

// The C++ side of every Intl instance (the object's opaque). `cached` holds
// a lazily created bound function (NumberFormat format, Collator compare,
// DateTimeFormat format, ECMA-402 §15.3.3 / §10.3.3 / §11.3.3), which refers
// back to the instance: both are traced so the cycle is collectable.
struct Object {
  virtual ~Object() = default;
  virtual void mark(JSRuntime* rt, JS_MarkFunc* markFunc) const;
  virtual void release(JSRuntime* rt);
  JSValue cached = JS_UNDEFINED;
};

JSClassID classId(JSContext* ctx, Kind kind);
// OrdinaryCreateFromConstructor(newTarget, "%Intl.X.prototype%") (ECMA-262
// §10.1.13): the prototype comes from newTarget, else the realm's intrinsic.
// Takes ownership of `data`; returns JS_EXCEPTION on failure.
JSValue newInstance(JSContext* ctx, JSValueConst newTarget, Kind kind, Object* data);
// The instance data of `value` when it is an object of `kind`; otherwise
// throws a TypeError naming `method` and returns null.
Object* unwrapAny(JSContext* ctx, JSValueConst value, Kind kind, const char* method);
template <class T>
T* unwrap(JSContext* ctx, JSValueConst value, Kind kind, const char* method) {
  return static_cast<T*>(unwrapAny(ctx, value, kind, method));
}

// Installs Intl[name] (a constructor whose prototype holds `protoFns` and
// @@toStringTag "Intl.<name>"), its supportedLocalesOf (every constructor but
// Locale) and the realm's class prototype. Returns the constructor (borrowed).
struct ConstructorSpec {
  Kind kind;
  const char* name;
  JSCFunction* constructor;
  int length;
  const JSCFunctionListEntry* protoFns;
  int protoCount;
  bool callable;  // NumberFormat, DateTimeFormat and Collator may be called without new
};
JSValueConst installConstructor(JSContext* ctx, JSValueConst intl, const ConstructorSpec& spec);
// A plain prototype for an internal class (segments and segment iterators).
void installInternalPrototype(JSContext* ctx, Kind kind, JSValueConst parent, const JSCFunctionListEntry* fns,
                              int count, const char* toStringTag);

// --- options (ECMA-402 §9.2.11-§9.2.16) ---------------------------------------------------

// GetOptionsObject: undefined -> a null-prototype object; objects pass;
// anything else throws a TypeError. Returns a new reference or JS_EXCEPTION.
JSValue getOptionsObject(JSContext* ctx, JSValueConst options);
// CoerceOptionsToObject: undefined -> an empty object, else ToObject.
JSValue coerceOptionsToObject(JSContext* ctx, JSValueConst options);
// GetOption(options, name, "string", values, fallback). Returns false with a
// pending exception; `out` is `fallback` ("" for undefined) when absent.
bool getStringOption(JSContext* ctx, JSValueConst options, const char* name,
                     std::initializer_list<const char*> values, const char* fallback, std::string& out);
// The same without a value list (ToString only).
bool getAnyStringOption(JSContext* ctx, JSValueConst options, const char* name, std::optional<std::string>& out);
// GetOption(options, name, "boolean"): -1 when undefined.
bool getBoolOption(JSContext* ctx, JSValueConst options, const char* name, int& out);
// GetNumberOption / DefaultNumberOption: `fallback` (may be -1, "undefined")
// when absent; RangeError outside [min, max].
bool getNumberOption(JSContext* ctx, JSValueConst options, const char* name, int min, int max, int fallback, int& out);
bool defaultNumberOption(JSContext* ctx, JSValueConst value, int min, int max, int fallback, int& out);

// For `ok = thrown(JS_ThrowRangeError(...))`: the throw helpers return
// JS_EXCEPTION, which is not a bool.
inline bool thrown(JSValue) { return false; }

// --- strings ------------------------------------------------------------------------------

std::string toUtf8(JSContext* ctx, JSValueConst value);  // ToString; "" on exception (check JS_HasException)
bool toUtf8Checked(JSContext* ctx, JSValueConst value, std::string& out);
std::string asciiLower(std::string_view s);
std::string asciiUpper(std::string_view s);
bool isAsciiAlpha(std::string_view s);
bool isAsciiDigits(std::string_view s);
bool isAsciiAlnum(std::string_view s);
// The number of code points of a UTF-8 string.
size_t codePointCount(std::string_view utf8);

// --- formatted parts ----------------------------------------------------------------------

struct Part {
  std::string type;
  std::string value;
  std::string source;  // formatRangeToParts: "startRange" / "endRange" / "shared"
  std::string unit;    // RelativeTimeFormat.formatToParts
};
using Parts = std::vector<Part>;
std::string joinParts(const Parts& parts);
JSValue partsToArray(JSContext* ctx, const Parts& parts);
// Creates an ordinary object from (name, value) pairs; values are strings,
// numbers or booleans given as JSValues (ownership taken).
JSValue makeObject(JSContext* ctx, std::vector<std::pair<const char*, JSValue>> props);

// --- locales (ECMA-402 §6.2, §9.2; UTS #35 unicode_locale_id) ----------------------------

struct LanguageTag {
  std::string language;  // lowercase, 2-3 or 5-8 letters
  std::string script;    // titlecase
  std::string region;    // uppercase letters or 3 digits
  std::vector<std::string> variants;
  std::vector<std::string> unicodeAttributes;                   // -u- attributes
  std::vector<std::pair<std::string, std::string>> keywords;  // -u- key/type, sorted by key
  std::vector<std::string> otherExtensions;                     // "t-...", "a-..." (singleton first)
  std::string privateUse;                                       // "x-..." or empty
  std::string baseName() const;
  std::string toString() const;
  const std::string* keyword(std::string_view key) const;
  void setKeyword(const std::string& key, const std::string& value);  // value "" removes
};

// IsStructurallyValidLanguageTag + CanonicalizeUnicodeLocaleId (§6.2.1-§6.2.2).
std::optional<LanguageTag> parseLanguageTag(std::string_view tag);
void canonicalizeTag(LanguageTag& tag);
// CanonicalizeLocaleList (§9.2.1). Returns false with a pending exception.
bool canonicalizeLocaleList(JSContext* ctx, JSValueConst locales, std::vector<std::string>& out);

// One relevant extension key of ResolveLocale (§9.2.7): its option override
// (empty = undefined) and the values the implementation supports.
struct ExtensionKey {
  const char* key;
  std::string option;
  std::vector<std::string> supported;  // the first entry is the default
};
struct ResolvedLocale {
  std::string locale;      // the resolved tag with the retained -u- keywords
  std::string dataLocale;  // always "en" data
  std::map<std::string, std::string> values;
};
ResolvedLocale resolveLocale(const std::vector<std::string>& requested, const std::vector<ExtensionKey>& keys);
// SupportedLocales (§9.2.10) of the en-only available set.
JSValue supportedLocalesOf(JSContext* ctx, JSValueConst locales, JSValueConst options);
std::string defaultLocale();
// True when ResolveLocale would treat `tag` as available (language "en").
bool isAvailableLocale(const std::string& tag);
// The Unicode extension "type" grammar: (3*8alphanum) *("-" (3*8alphanum)).
bool isUnicodeType(std::string_view value);
// Intl.Locale's [[InitializedLocale]] tag, for the locale lists of services.
std::optional<std::string> localeObjectTag(JSContext* ctx, JSValueConst value);

// --- shared data --------------------------------------------------------------------------

// ISO 4217 minor units as Chrome reports them (default 2).
int currencyDigits(std::string_view code);
// The CLDR en display name of a currency ("US Dollar"), or null.
const char* currencyDisplayName(std::string_view code);
bool isWellFormedCurrencyCode(std::string_view code);
// The ISO 4217 codes with en data (Intl.supportedValuesOf("currency")).
std::vector<std::string> knownCurrencies();
// IsSanctionedSingleUnitIdentifier (§6.6.2 table 2).
bool isSanctionedUnit(std::string_view unit);
extern const char* const kSanctionedUnits[];
extern const int kSanctionedUnitCount;

// en plural rules (CLDR plurals.xml / ordinals.xml) over a formatted decimal
// string ("1", "1.0", "21"). Returns "one", "two", "few" or "other".
const char* pluralCategory(std::string_view formatted, bool ordinal);

// Installers of the individual services (one per source file).
void installLocale(JSContext* ctx, JSValueConst intl);
void installNumberFormat(JSContext* ctx, JSValueConst intl);
void installPluralRules(JSContext* ctx, JSValueConst intl);
void installDateTimeFormat(JSContext* ctx, JSValueConst intl);
void installCollator(JSContext* ctx, JSValueConst intl);
void installSegmenter(JSContext* ctx, JSValueConst intl);
void installListFormat(JSContext* ctx, JSValueConst intl);
void installRelativeTimeFormat(JSContext* ctx, JSValueConst intl);
void installDisplayNames(JSContext* ctx, JSValueConst intl);
void installLocaleSensitiveBuiltins(JSContext* ctx, JSValueConst global, JSValueConst intl);

// Helpers the built-in overrides (§19) use.
JSValue numberToLocaleString(JSContext* ctx, JSValueConst x, JSValueConst locales, JSValueConst options);
// required: "any" / "date" / "time"; defaults: "all" / "date" / "time".
JSValue dateToLocaleString(JSContext* ctx, double t, JSValueConst locales, JSValueConst options, const char* required,
                           const char* defaults);
JSValue collatorCompareStrings(JSContext* ctx, JSValueConst a, JSValueConst b, JSValueConst locales,
                               JSValueConst options);

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
