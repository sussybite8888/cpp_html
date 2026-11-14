// Intl.DisplayNames (ECMA-402 §12) with CLDR en names: regions, languages
// (dialect and standard forms), scripts, currencies, calendars and
// date-time fields; CanonicalCodeForDisplayNames (§12.5.1). Unknown codes
// fall back to the code (or undefined with fallback "none"). Like V8, the
// script and region tables are matched with the code's own casing.
// Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <cstring>

#include "js/intl/intl_internal.h"

namespace web::js::intl {

namespace {

// "code=name|" lists (CLDR en localeDisplayNames, read from Chrome 157).
const char kRegions[] =
    "AD=Andorra|AE=United Arab Emirates|AF=Afghanistan|AG=Antigua & Barbuda|AL=Albania|AM=Armenia|AO=Angola|"
    "AR=Argentina|AT=Austria|AU=Australia|AZ=Azerbaijan|BA=Bosnia & Herzegovina|BB=Barbados|BD=Bangladesh|"
    "BE=Belgium|BF=Burkina Faso|BG=Bulgaria|BH=Bahrain|BI=Burundi|BJ=Benin|BN=Brunei|BO=Bolivia|BR=Brazil|"
    "BS=Bahamas|BT=Bhutan|BW=Botswana|BY=Belarus|BZ=Belize|CA=Canada|CD=Congo - Kinshasa|"
    "CF=Central African Republic|CG=Congo - Brazzaville|CH=Switzerland|CI=C\xC3\xB4te d\xE2\x80\x99Ivoire|"
    "CL=Chile|CM=Cameroon|CN=China|CO=Colombia|CR=Costa Rica|CU=Cuba|CV=Cape Verde|CY=Cyprus|CZ=Czechia|"
    "DE=Germany|DJ=Djibouti|DK=Denmark|DM=Dominica|DO=Dominican Republic|DZ=Algeria|EC=Ecuador|EE=Estonia|"
    "EG=Egypt|ER=Eritrea|ES=Spain|ET=Ethiopia|FI=Finland|FJ=Fiji|FM=Micronesia|FR=France|GA=Gabon|"
    "GB=United Kingdom|GD=Grenada|GE=Georgia|GH=Ghana|GM=Gambia|GN=Guinea|GQ=Equatorial Guinea|GR=Greece|"
    "GT=Guatemala|GW=Guinea-Bissau|GY=Guyana|HK=Hong Kong|HN=Honduras|HR=Croatia|HT=Haiti|HU=Hungary|"
    "ID=Indonesia|IE=Ireland|IL=Israel|IN=India|IQ=Iraq|IR=Iran|IS=Iceland|IT=Italy|JM=Jamaica|JO=Jordan|"
    "JP=Japan|KE=Kenya|KG=Kyrgyzstan|KH=Cambodia|KI=Kiribati|KM=Comoros|KN=St. Kitts & Nevis|KP=North Korea|"
    "KR=South Korea|KW=Kuwait|KZ=Kazakhstan|LA=Laos|LB=Lebanon|LC=St. Lucia|LI=Liechtenstein|LK=Sri Lanka|"
    "LR=Liberia|LS=Lesotho|LT=Lithuania|LU=Luxembourg|LV=Latvia|LY=Libya|MA=Morocco|MC=Monaco|MD=Moldova|"
    "ME=Montenegro|MG=Madagascar|MH=Marshall Islands|MK=North Macedonia|ML=Mali|MM=Myanmar (Burma)|MN=Mongolia|"
    "MO=Macao|MR=Mauritania|MT=Malta|MU=Mauritius|MV=Maldives|MW=Malawi|MX=Mexico|MY=Malaysia|MZ=Mozambique|"
    "NA=Namibia|NE=Niger|NG=Nigeria|NI=Nicaragua|NL=Netherlands|NO=Norway|NP=Nepal|NR=Nauru|NZ=New Zealand|"
    "OM=Oman|PA=Panama|PE=Peru|PG=Papua New Guinea|PH=Philippines|PK=Pakistan|PL=Poland|PR=Puerto Rico|"
    "PS=Palestine|PT=Portugal|PW=Palau|PY=Paraguay|QA=Qatar|RO=Romania|RS=Serbia|RU=Russia|RW=Rwanda|"
    "SA=Saudi Arabia|SB=Solomon Islands|SC=Seychelles|SD=Sudan|SE=Sweden|SG=Singapore|SI=Slovenia|SK=Slovakia|"
    "SL=Sierra Leone|SM=San Marino|SN=Senegal|SO=Somalia|SR=Suriname|SS=South Sudan|"
    "ST=S\xC3\xA3o Tom\xC3\xA9 & Pr\xC3\xADncipe|SV=El Salvador|SY=Syria|SZ=Eswatini|TD=Chad|TG=Togo|TH=Thailand|"
    "TJ=Tajikistan|TL=Timor-Leste|TM=Turkmenistan|TN=Tunisia|TO=Tonga|TR=T\xC3\xBCrkiye|TT=Trinidad & Tobago|"
    "TV=Tuvalu|TW=Taiwan|TZ=Tanzania|UA=Ukraine|UG=Uganda|US=United States|UY=Uruguay|UZ=Uzbekistan|"
    "VA=Vatican City|VC=St. Vincent & Grenadines|VE=Venezuela|VN=Vietnam|VU=Vanuatu|WS=Samoa|XK=Kosovo|YE=Yemen|"
    "ZA=South Africa|ZM=Zambia|ZW=Zimbabwe|419=Latin America|EU=European Union|UN=United Nations|"
    "ZZ=Unknown Region|";
const char kLanguages[] =
    "af=Afrikaans|am=Amharic|ar=Arabic|as=Assamese|az=Azerbaijani|be=Belarusian|bg=Bulgarian|bn=Bangla|"
    "bs=Bosnian|ca=Catalan|cs=Czech|cy=Welsh|da=Danish|de=German|el=Greek|en=English|eo=Esperanto|es=Spanish|"
    "et=Estonian|eu=Basque|fa=Persian|fi=Finnish|fil=Filipino|fr=French|ga=Irish|gl=Galician|gu=Gujarati|"
    "ha=Hausa|he=Hebrew|hi=Hindi|hr=Croatian|hu=Hungarian|hy=Armenian|id=Indonesian|ig=Igbo|is=Icelandic|"
    "it=Italian|ja=Japanese|jv=Javanese|ka=Georgian|kk=Kazakh|km=Khmer|kn=Kannada|ko=Korean|ku=Kurdish|ky=Kyrgyz|"
    "la=Latin|lb=Luxembourgish|lo=Lao|lt=Lithuanian|lv=Latvian|mg=Malagasy|mi=M\xC4\x81ori|mk=Macedonian|"
    "ml=Malayalam|mn=Mongolian|mr=Marathi|ms=Malay|mt=Maltese|my=Burmese|nb=Norwegian Bokm\xC3\xA5l|ne=Nepali|"
    "nl=Dutch|nn=Norwegian Nynorsk|no=Norwegian|or=Odia|pa=Punjabi|pl=Polish|ps=Pashto|pt=Portuguese|qu=Quechua|"
    "ro=Romanian|ru=Russian|rw=Kinyarwanda|sd=Sindhi|si=Sinhala|sk=Slovak|sl=Slovenian|so=Somali|sq=Albanian|"
    "sr=Serbian|su=Sundanese|sv=Swedish|sw=Swahili|ta=Tamil|te=Telugu|tg=Tajik|th=Thai|tk=Turkmen|tl=Filipino|"
    "tr=Turkish|tt=Tatar|ug=Uyghur|uk=Ukrainian|ur=Urdu|uz=Uzbek|vi=Vietnamese|xh=Xhosa|yi=Yiddish|yo=Yoruba|"
    "zh=Chinese|zu=Zulu|yue=Cantonese|haw=Hawaiian|und=root|";
const char kDialects[] =
    "ar-001=Modern Standard Arabic|de-AT=Austrian German|de-CH=Swiss High German|en-AU=Australian English|"
    "en-CA=Canadian English|en-GB=British English|en-US=American English|es-419=Latin American Spanish|"
    "es-ES=European Spanish|es-MX=Mexican Spanish|fa-AF=Dari|fr-CA=Canadian French|fr-CH=Swiss French|"
    "nds-NL=nds (Netherlands)|nl-BE=Flemish|pt-BR=Brazilian Portuguese|pt-PT=European Portuguese|ro-MD=Moldavian|"
    "sw-CD=Congo Swahili|zh-Hans=Simplified Chinese|zh-Hant=Traditional Chinese|";
const char kScripts[] =
    "Arab=Arabic|Armn=Armenian|Beng=Bangla|Cyrl=Cyrillic|Deva=Devanagari|Ethi=Ethiopic|Geor=Georgian|Grek=Greek|"
    "Gujr=Gujarati|Guru=Gurmukhi|Hang=Hangul|Hani=Han|Hans=Simplified|Hant=Traditional|Hebr=Hebrew|Hira=Hiragana|"
    "Jpan=Japanese|Kana=Katakana|Khmr=Khmer|Knda=Kannada|Kore=Korean|Laoo=Lao|Latn=Latin|Mlym=Malayalam|"
    "Mong=Mongolian|Mymr=Myanmar|Orya=Odia|Sinh=Sinhala|Taml=Tamil|Telu=Telugu|Thaa=Thaana|Thai=Thai|"
    "Tibt=Tibetan|Zsym=Symbols|Zxxx=Unwritten|Zyyy=Common|Zzzz=Unknown Script|";
const char kCalendars[] =
    "buddhist=Buddhist Calendar|chinese=Chinese Calendar|coptic=Coptic Calendar|dangi=Dangi Calendar|"
    "ethioaa=Ethiopic Amete Alem Calendar|ethiopic=Ethiopic Calendar|gregory=Gregorian Calendar|"
    "hebrew=Hebrew Calendar|indian=Indian National Calendar|islamic=Hijri Calendar|"
    "islamic-civil=Hijri Calendar (tabular, civil epoch)|islamic-rgsa=Hijri Calendar (Saudi Arabia, sighting)|"
    "islamic-tbla=Hijri Calendar (tabular, astronomical epoch)|islamic-umalqura=Hijri Calendar (Umm al-Qura)|"
    "iso8601=Gregorian Calendar (ISO 8601 Weeks)|japanese=Japanese Calendar|persian=Persian Calendar|"
    "roc=Minguo Calendar|";

struct FieldNames {
  const char* field;
  const char* longName;
  const char* shortName;
  const char* narrowName;
};
const FieldNames kFields[] = {
    {"era", "era", "era", "era"},
    {"year", "year", "yr.", "yr"},
    {"quarter", "quarter", "qtr.", "qtr"},
    {"month", "month", "mo.", "mo"},
    {"weekOfYear", "week", "wk.", "wk"},
    {"weekday", "day of the week", "day of wk.", "day of wk."},
    {"day", "day", "day", "day"},
    {"dayPeriod", "AM/PM", "AM/PM", "AM/PM"},
    {"hour", "hour", "hr.", "hr"},
    {"minute", "minute", "min.", "min"},
    {"second", "second", "sec.", "sec"},
    {"timeZoneName", "time zone", "zone", "zone"},
};

std::optional<std::string> lookup(const char* table, std::string_view code) {
  std::string_view t(table);
  std::string needle = std::string(code) + "=";
  size_t at = 0;
  while (at < t.size()) {
    size_t end = t.find('|', at);
    if (end == std::string_view::npos) end = t.size();
    std::string_view entry = t.substr(at, end - at);
    if (entry.substr(0, needle.size()) == needle) return std::string(entry.substr(needle.size()));
    at = end + 1;
  }
  return std::nullopt;
}

struct DisplayNamesData final : Object {
  std::string locale;
  std::string style = "long";
  std::string type;
  std::string fallback = "code";
  std::string languageDisplay = "dialect";
};

JSValue displayNamesConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, requested)) return JS_EXCEPTION;
  JSValue options = getOptionsObject(ctx, argc > 1 ? argv[1] : JS_UNDEFINED);
  if (JS_IsException(options)) return options;
  auto* data = new DisplayNamesData();
  std::string matcher;
  bool ok = getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) &&
            getStringOption(ctx, options, "style", {"narrow", "short", "long"}, "long", data->style) &&
            getStringOption(ctx, options, "type",
                            {"language", "region", "script", "currency", "calendar", "dateTimeField"}, "", data->type);
  if (ok && data->type.empty()) ok = thrown(JS_ThrowTypeError(ctx, "Required option 'type' is missing"));
  ok = ok && getStringOption(ctx, options, "fallback", {"code", "none"}, "code", data->fallback) &&
       getStringOption(ctx, options, "languageDisplay", {"dialect", "standard"}, "dialect", data->languageDisplay);
  JS_FreeValue(ctx, options);
  if (!ok) {
    delete data;
    return JS_EXCEPTION;
  }
  data->locale = resolveLocale(requested, {}).locale;
  return newInstance(ctx, newTarget, Kind::DisplayNames, data);
}

// The en name of a language tag: a dialect name ("American English"), or
// the language with its script, region and variants in parentheses.
std::string languageName(const LanguageTag& tag, bool dialect) {
  std::string base = tag.language;
  if (dialect) {
    if (!tag.region.empty())
      if (auto name = lookup(kDialects, tag.language + "-" + tag.region); name && tag.script.empty() && tag.variants.empty())
        return *name;
    if (!tag.script.empty())
      if (auto name = lookup(kDialects, tag.language + "-" + tag.script); name && tag.region.empty() && tag.variants.empty())
        return *name;
  }
  std::string name = lookup(kLanguages, tag.language).value_or(tag.language);
  std::vector<std::string> qualifiers;
  if (!tag.script.empty()) qualifiers.push_back(lookup(kScripts, tag.script).value_or(tag.script));
  if (!tag.region.empty()) qualifiers.push_back(lookup(kRegions, tag.region).value_or(tag.region));
  for (const std::string& v : tag.variants) qualifiers.push_back(asciiUpper(v));
  if (qualifiers.empty()) return name;
  name += " (";
  for (size_t i = 0; i < qualifiers.size(); ++i) name += (i ? ", " : "") + qualifiers[i];
  return name + ")";
}

// Intl.DisplayNames.prototype.of(code) (§12.3.3).
JSValue displayNamesOf(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  auto* dn = unwrap<DisplayNamesData>(ctx, thisVal, Kind::DisplayNames, "of");
  if (!dn) return JS_EXCEPTION;
  std::string code;
  if (!toUtf8Checked(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, code)) return JS_EXCEPTION;
  std::optional<std::string> name;
  const std::string& type = dn->type;
  auto invalid = [&] { return JS_ThrowRangeError(ctx, "invalid_argument"); };
  if (type == "language") {
    std::optional<LanguageTag> tag = parseLanguageTag(code);
    if (!tag || !tag->keywords.empty() || !tag->unicodeAttributes.empty() || !tag->otherExtensions.empty() ||
        !tag->privateUse.empty())
      return invalid();
    if (tag->language == "und" && tag->script.empty() && tag->region.empty()) {
      name = "root";
    } else {
      name = languageName(*tag, dn->languageDisplay == "dialect");
      if (*name == tag->baseName() && !lookup(kLanguages, tag->language)) name.reset();
    }
    code = tag->baseName();
  } else if (type == "region") {
    if (!((code.size() == 2 && isAsciiAlpha(code)) || (code.size() == 3 && isAsciiDigits(code)))) return invalid();
    name = lookup(kRegions, code);
    if (name && dn->style != "long") {
      if (code == "US") name = "US";
      if (code == "GB") name = "UK";
      if (code == "BA") name = "Bosnia";
    }
  } else if (type == "script") {
    if (code.size() != 4 || !isAsciiAlpha(code)) return invalid();
    name = lookup(kScripts, code);
  } else if (type == "currency") {
    if (!isWellFormedCurrencyCode(code)) return invalid();
    code = asciiUpper(code);
    if (const char* n = currencyDisplayName(code)) name = n;
  } else if (type == "calendar") {
    if (!isUnicodeType(code)) return invalid();
    name = lookup(kCalendars, asciiLower(code) == "gregorian" ? "gregory" : asciiLower(code));
  } else {
    for (const FieldNames& f : kFields) {
      if (code == f.field) {
        name = dn->style == "short" ? f.shortName : dn->style == "narrow" ? f.narrowName : f.longName;
      }
    }
    if (!name) return invalid();
  }
  if (name) return JS_NewString(ctx, name->c_str());
  if (dn->fallback == "none") return JS_UNDEFINED;
  return JS_NewString(ctx, code.c_str());
}

JSValue displayNamesResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  auto* dn = unwrap<DisplayNamesData>(ctx, thisVal, Kind::DisplayNames, "resolvedOptions");
  if (!dn) return JS_EXCEPTION;
  std::vector<std::pair<const char*, JSValue>> props = {{"locale", JS_NewString(ctx, dn->locale.c_str())},
                                                         {"style", JS_NewString(ctx, dn->style.c_str())},
                                                         {"type", JS_NewString(ctx, dn->type.c_str())},
                                                         {"fallback", JS_NewString(ctx, dn->fallback.c_str())}};
  if (dn->type == "language") props.push_back({"languageDisplay", JS_NewString(ctx, dn->languageDisplay.c_str())});
  return makeObject(ctx, std::move(props));
}

const JSCFunctionListEntry kDisplayNamesProto[] = {
    JS_CFUNC_DEF("of", 1, displayNamesOf),
    JS_CFUNC_DEF("resolvedOptions", 0, displayNamesResolvedOptions),
};

}  // namespace

void installDisplayNames(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::DisplayNames, "DisplayNames", displayNamesConstructor, 2, kDisplayNamesProto,
                      static_cast<int>(sizeof(kDisplayNamesProto) / sizeof(kDisplayNamesProto[0])), false});
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
