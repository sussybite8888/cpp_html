// CLDR en data of Intl.NumberFormat and Intl.PluralRules (ECMA-402 §6.3,
// §6.6, §15, §16): the sanctioned units with their short / narrow / long
// patterns, ISO 4217 currencies with their en symbols and names, the
// currency minor units, and the en cardinal and ordinal plural rules. The
// tables were read from Chrome 157 (ICU's CLDR data), one row per unit or
// currency. Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <cstring>
#include <string>
#include <vector>

#include "js/intl/intl_internal.h"
#include "js/intl/number_format.h"

namespace web::js::intl {

namespace {

// "id|short one|short other|narrow one|narrow other|long one|long other;"
// with the text after "{0}" of each CLDR en unit pattern.
const char kUnitTable[] =
    "acre| ac| ac|ac|ac| acre| acres;bit| bit| bit|bit|bit| bit| bits;byte| byte| byte|B|B| byte| bytes;"
    "celsius|\xC2\xB0""C|\xC2\xB0""C|\xC2\xB0""C|\xC2\xB0""C| degree Celsius| degrees Celsius;"
    "centimeter| cm| cm|cm|cm| centimeter| centimeters;day| day| days|d|d| day| days;"
    "degree| deg| deg|\xC2\xB0|\xC2\xB0| degree| degrees;"
    "fahrenheit|\xC2\xB0""F|\xC2\xB0""F|\xC2\xB0|\xC2\xB0| degree Fahrenheit| degrees Fahrenheit;"
    "fluid-ounce| fl oz| fl oz|fl oz|fl oz| fluid ounce| fluid ounces;"
    "foot| ft| ft|\xE2\x80\xB2|\xE2\x80\xB2| foot| feet;gallon| gal| gal|gal|gal| gallon| gallons;"
    "gigabit| Gb| Gb|Gb|Gb| gigabit| gigabits;gigabyte| GB| GB|GB|GB| gigabyte| gigabytes;"
    "gram| g| g|g|g| gram| grams;hectare| ha| ha|ha|ha| hectare| hectares;hour| hr| hr|h|h| hour| hours;"
    "inch| in| in|\xE2\x80\xB3|\xE2\x80\xB3| inch| inches;kilobit| kb| kb|kb|kb| kilobit| kilobits;"
    "kilobyte| kB| kB|kB|kB| kilobyte| kilobytes;kilogram| kg| kg|kg|kg| kilogram| kilograms;"
    "kilometer| km| km|km|km| kilometer| kilometers;liter| L| L|L|L| liter| liters;"
    "megabit| Mb| Mb|Mb|Mb| megabit| megabits;megabyte| MB| MB|MB|MB| megabyte| megabytes;"
    "meter| m| m|m|m| meter| meters;"
    "microsecond| \xCE\xBCs| \xCE\xBCs|\xCE\xBCs|\xCE\xBCs| microsecond| microseconds;"
    "mile| mi| mi|mi|mi| mile| miles;mile-scandinavian| smi| smi|smi|smi| mile-scandinavian| miles-scandinavian;"
    "milliliter| mL| mL|mL|mL| milliliter| milliliters;millimeter| mm| mm|mm|mm| millimeter| millimeters;"
    "millisecond| ms| ms|ms|ms| millisecond| milliseconds;minute| min| min|m|m| minute| minutes;"
    "month| mth| mths|m|m| month| months;nanosecond| ns| ns|ns|ns| nanosecond| nanoseconds;"
    "ounce| oz| oz|oz|oz| ounce| ounces;percent|%|%|%|%| percent| percent;"
    "petabyte| PB| PB|PB|PB| petabyte| petabytes;pound| lb| lb|#|#| pound| pounds;"
    "second| sec| sec|s|s| second| seconds;stone| st| st|st|st| stone| stones;"
    "terabit| Tb| Tb|Tb|Tb| terabit| terabits;terabyte| TB| TB|TB|TB| terabyte| terabytes;"
    "week| wk| wks|w|w| week| weeks;yard| yd| yd|yd|yd| yard| yards;year| yr| yrs|y|y| year| years;";

struct UnitData {
  std::string id;
  std::string patterns[6];
};

// Splits a packed "a|b|c;" table into rows of fields.
std::vector<std::vector<std::string>> unpack(const char* table) {
  std::vector<std::vector<std::string>> rows;
  std::string_view t(table);
  size_t at = 0;
  while (at < t.size()) {
    size_t end = t.find(';', at);
    if (end == std::string_view::npos) end = t.size();
    std::vector<std::string> fields;
    std::string_view row = t.substr(at, end - at);
    size_t f = 0;
    while (true) {
      size_t bar = row.find('|', f);
      fields.emplace_back(row.substr(f, bar == std::string_view::npos ? std::string_view::npos : bar - f));
      if (bar == std::string_view::npos) break;
      f = bar + 1;
    }
    rows.push_back(std::move(fields));
    at = end + 1;
  }
  return rows;
}

const std::vector<UnitData>& units() {
  static const std::vector<UnitData>* table = [] {
    auto* out = new std::vector<UnitData>();
    for (auto& row : unpack(kUnitTable)) {
      if (row.size() < 7) continue;
      UnitData u{row[0], {}};
      for (int i = 0; i < 6; ++i) u.patterns[i] = row[i + 1];
      out->push_back(std::move(u));
    }
    return out;
  }();
  return *table;
}

// Per-unit patterns of the denominator of "X-per-Y" (CLDR perUnitPattern,
// en short and narrow); other denominators use their short name.
struct PerUnit {
  const char* id;
  const char* shortName;
  const char* narrowName;
};
const PerUnit kPerUnits[] = {
    {"second", "s", "s"}, {"minute", "min", "min"}, {"hour", "h", "h"}, {"day", "d", "d"}, {"week", "w", "w"},
    {"month", "m", "m"},  {"year", "y", "y"},       {"gallon", "gal US", "gal"},
};

const UnitData* findUnit(std::string_view id) {
  for (const UnitData& u : units())
    if (id == u.id) return &u;
  return nullptr;
}

std::string trimmed(const std::string& s) {
  std::string out(s);
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  return out;
}

// "code|symbol|narrow|one|other|display;" (CLDR en currencies). Empty
// fields default: symbol and names to the code, narrow to the symbol, other
// to one + "s" ("=": same as one), display to the title-cased one.
const char kCurrencyTable[] =
    "AED|||UAE dirham||United Arab Emirates Dirham;AFN||\xD8\x8B|Afghan Afghani;"
    "ALL|||Albanian lek|Albanian lek\xC3\xAB;AMD||\xD6\x8F|Armenian dram;ANG|||Netherlands Antillean guilder;"
    "AOA||Kz|Angolan kwanza;ARS||$|Argentine peso;AUD|A$|$|Australian dollar;AWG|||Aruban florin|=;"
    "AZN||\xE2\x82\xBC|Azerbaijani manat;BAM||KM|Bosnia-Herzegovina convertible mark;BBD||$|Barbadian dollar;"
    "BDT||\xE0\xA7\xB3|Bangladeshi taka;BGN|||Bulgarian lev|Bulgarian leva;BHD|||Bahraini dinar;"
    "BIF|||Burundian franc;BMD||$|Bermudan dollar;BND||$|Brunei dollar;BOB||Bs|Bolivian boliviano;"
    "BRL|R$||Brazilian real;BSD||$|Bahamian dollar;BTN|||Bhutanese ngultrum;BWP||P|Botswanan pula;"
    "BYN|||Belarusian ruble;BZD||$|Belize dollar;CAD|CA$|$|Canadian dollar;CDF|||Congolese franc;"
    "CHF|||Swiss franc;CLP||$|Chilean peso;CNY|CN\xC2\xA5|\xC2\xA5|Chinese yuan|=;COP||$|Colombian peso;"
    "CRC||\xE2\x82\xA1|Costa Rican col\xC3\xB3n;CUC||$|Cuban convertible peso;CUP||$|Cuban peso;"
    "CVE|||Cape Verdean escudo;CZK||K\xC4\x8D|Czech koruna;DJF|||Djiboutian franc;"
    "DKK||kr|Danish krone|Danish kroner;DOP||$|Dominican peso;DZD|||Algerian dinar;EGP||E\xC2\xA3|Egyptian pound;"
    "ERN|||Eritrean nakfa;ETB|||Ethiopian birr;EUR|\xE2\x82\xAC||euro;FJD||$|Fijian dollar;"
    "FKP||\xC2\xA3|Falkland Islands pound;GBP|\xC2\xA3||British pound;GEL||\xE2\x82\xBE|Georgian lari;"
    "GHS||GH\xE2\x82\xB5|Ghanaian cedi;GIP||\xC2\xA3|Gibraltar pound;GMD|||Gambian dalasi;GNF||FG|Guinean franc;"
    "GTQ||Q|Guatemalan quetzal;GYD||$|Guyanaese dollar;HKD|HK$|$|Hong Kong dollar;HNL||L|Honduran lempira;"
    "HRK||kn|Croatian kuna;HTG|||Haitian gourde;HUF||Ft|Hungarian forint;IDR||Rp|Indonesian rupiah;"
    "ILS|\xE2\x82\xAA||Israeli new shekel;INR|\xE2\x82\xB9||Indian rupee;IQD|||Iraqi dinar;IRR|||Iranian rial;"
    "ISK||kr|Icelandic kr\xC3\xB3na|Icelandic kr\xC3\xB3nur;JMD||$|Jamaican dollar;JOD|||Jordanian dinar;"
    "JPY|\xC2\xA5||Japanese yen|=;KES|||Kenyan shilling;KGS||\xE2\x83\x80|Kyrgyz som;"
    "KHR||\xE1\x9F\x9B|Cambodian riel;KMF||CF|Comorian franc;KPW||\xE2\x82\xA9|North Korean won|=;"
    "KRW|\xE2\x82\xA9||South Korean won|=;KWD|||Kuwaiti dinar;KYD||$|Cayman Islands dollar;"
    "KZT||\xE2\x82\xB8|Kazakhstani tenge;LAK||\xE2\x82\xAD|Laotian kip;LBP||L\xC2\xA3|Lebanese pound;"
    "LKR||Rs|Sri Lankan rupee;LRD||$|Liberian dollar;LSL|||Lesotho loti;LYD|||Libyan dinar;MAD|||Moroccan dirham;"
    "MDL|||Moldovan leu|Moldovan lei;MGA||Ar|Malagasy ariary|Malagasy ariaries;"
    "MKD|||Macedonian denar|Macedonian denari;MMK||K|Myanmar kyat;MNT||\xE2\x82\xAE|Mongolian tugrik;"
    "MOP|||Macanese pataca;MRU|||Mauritanian ouguiya;MUR||Rs|Mauritian rupee;MVR|||Maldivian rufiyaa;"
    "MWK|||Malawian kwacha;MXN|MX$|$|Mexican peso;MYR||RM|Malaysian ringgit;MZN|||Mozambican metical;"
    "NAD||$|Namibian dollar;NGN||\xE2\x82\xA6|Nigerian naira;NIO||C$|Nicaraguan c\xC3\xB3rdoba;"
    "NOK||kr|Norwegian krone|Norwegian kroner;NPR||Rs|Nepalese rupee;NZD|NZ$|$|New Zealand dollar;"
    "OMR|||Omani rial;PAB|||Panamanian balboa;PEN|||Peruvian sol|Peruvian soles;PGK|||Papua New Guinean kina|=;"
    "PHP|\xE2\x82\xB1||Philippine peso;PKR||Rs|Pakistani rupee;PLN||z\xC5\x82|Polish zloty;"
    "PYG||\xE2\x82\xB2|Paraguayan guarani;QAR|||Qatari riyal;RON||lei|Romanian leu|Romanian lei;"
    "RSD|||Serbian dinar;RUB||\xE2\x82\xBD|Russian ruble;RWF||RF|Rwandan franc;SAR|||Saudi riyal;"
    "SBD||$|Solomon Islands dollar;SCR|||Seychellois rupee;SDG|||Sudanese pound;"
    "SEK||kr|Swedish krona|Swedish kronor;SGD||$|Singapore dollar;SHP||\xC2\xA3|St. Helena pound;"
    "SLL|||Sierra Leonean leone (1964\xE2\x80\x94""2022)|Sierra Leonean leones (1964\xE2\x80\x94""2022);"
    "SOS|||Somali shilling;SRD||$|Surinamese dollar;SSP||\xC2\xA3|South Sudanese pound;"
    "STN||Db|S\xC3\xA3o Tom\xC3\xA9 & Pr\xC3\xADncipe dobra;SVC|||Salvadoran col\xC3\xB3n|Salvadoran colones;"
    "SYP||\xC2\xA3|Syrian pound;SZL|||Swazi lilangeni|Swazi emalangeni;THB||\xE0\xB8\xBF|Thai baht|=;"
    "TJS|||Tajikistani somoni;TMT|||Turkmenistani manat|=;TND|||Tunisian dinar;TOP||T$|Tongan pa\xCA\xBB""anga|=;"
    "TRY||\xE2\x82\xBA|Turkish lira|Turkish Lira;TTD||$|Trinidad & Tobago dollar;TWD|NT$|$|New Taiwan dollar;"
    "TZS|||Tanzanian shilling;UAH||\xE2\x82\xB4|Ukrainian hryvnia;UGX|||Ugandan shilling;USD|$||US dollar;"
    "UYU||$|Uruguayan peso;UZS|||Uzbekistani som|=;VES|||Venezuelan bol\xC3\xADvar;"
    "VND|\xE2\x82\xAB||Vietnamese dong|=;VUV|||Vanuatu vatu;WST|||Samoan tala|=;"
    "XAF|FCFA||Central African CFA franc;XCD|EC$|$|East Caribbean dollar;XDR|||special drawing rights|=;"
    "XOF|F\xE2\x80\xAF""CFA||West African CFA franc;XPF|CFPF||CFP franc;XSU|||Sucre;YER|||Yemeni rial;"
    "ZAR||R|South African rand|=;ZMW||ZK|Zambian kwacha;"
    "ZWL|||Zimbabwean dollar (2009\xE2\x80\x93""2024)|Zimbabwean dollars (2009\xE2\x80\x93""2024);";

struct CurrencyData {
  std::string code, symbol, narrow, one, other, display;
};

std::string titleCase(const std::string& s) {
  std::string out = s;
  bool start = true;
  for (char& c : out) {
    if (start && c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    start = c == ' ';
  }
  return out;
}

const std::vector<CurrencyData>& currencies() {
  static const std::vector<CurrencyData>* table = [] {
    auto* out = new std::vector<CurrencyData>();
    for (auto& row : unpack(kCurrencyTable)) {
      row.resize(6);
      CurrencyData c;
      c.code = row[0];
      c.symbol = row[1].empty() ? c.code : row[1];
      c.narrow = row[2].empty() ? c.symbol : row[2];
      c.one = row[3].empty() ? c.code : row[3];
      c.other = row[4].empty() ? (row[3].empty() ? c.code : c.one + "s") : row[4] == "=" ? c.one : row[4];
      c.display = row[5].empty() ? titleCase(c.one) : row[5];
      out->push_back(std::move(c));
    }
    return out;
  }();
  return *table;
}

const CurrencyData* findCurrency(std::string_view code) {
  for (const CurrencyData& c : currencies())
    if (code == c.code) return &c;
  return nullptr;
}

}  // namespace

const char* const kSanctionedUnits[] = {
    "acre",       "bit",        "byte",       "celsius",     "centimeter", "day",         "degree",
    "fahrenheit", "fluid-ounce", "foot",      "gallon",      "gigabit",    "gigabyte",    "gram",
    "hectare",    "hour",       "inch",       "kilobit",     "kilobyte",   "kilogram",    "kilometer",
    "liter",      "megabit",    "megabyte",   "meter",       "microsecond", "mile",       "mile-scandinavian",
    "milliliter", "millimeter", "millisecond", "minute",     "month",      "nanosecond",  "ounce",
    "percent",    "petabyte",   "pound",      "second",      "stone",      "terabit",     "terabyte",
    "week",       "yard",       "year"};
const int kSanctionedUnitCount = static_cast<int>(sizeof(kSanctionedUnits) / sizeof(kSanctionedUnits[0]));

// IsSanctionedSingleUnitIdentifier (§6.6.2).
bool isSanctionedUnit(std::string_view unit) {
  for (const char* u : kSanctionedUnits)
    if (unit == u) return true;
  return false;
}

// IsWellFormedUnitIdentifier (§6.6.3): a sanctioned unit or "X-per-Y".
bool isWellFormedUnitIdentifier(std::string_view unit) {
  if (isSanctionedUnit(unit)) return true;
  size_t per = unit.find("-per-");
  if (per == std::string_view::npos) return false;
  return isSanctionedUnit(unit.substr(0, per)) && isSanctionedUnit(unit.substr(per + 5));
}

std::string unitPattern(std::string_view unit, std::string_view width, bool plural) {
  int w = width == "narrow" ? 2 : width == "long" ? 4 : 0;
  if (const UnitData* u = findUnit(unit)) return std::string("{0}") + u->patterns[w + (plural ? 1 : 0)];
  // CLDR's own compound units.
  if (unit == "mile-per-hour" && w != 4) return w ? "{0}mph" : "{0} mph";
  if (unit == "mile-per-gallon" && w != 4) return w ? "{0}mpg" : "{0} mpg";
  size_t per = unit.find("-per-");
  if (per == std::string_view::npos) return std::string();
  const UnitData* num = findUnit(unit.substr(0, per));
  const UnitData* den = findUnit(unit.substr(per + 5));
  if (!num || !den) return std::string();
  std::string numerator = std::string("{0}") + num->patterns[w + (plural ? 1 : 0)];
  if (w == 4) return numerator + " per " + trimmed(den->patterns[4]);
  for (const PerUnit& p : kPerUnits)
    if (std::string_view(p.id) == den->id) return numerator + "/" + (w ? p.narrowName : p.shortName);
  // A narrow name without letters (′, ″, #, °) gives way to the short one.
  std::string narrowName = trimmed(den->patterns[w]);
  bool letters = false;
  for (char ch : narrowName) letters = letters || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
  return numerator + "/" + (letters ? narrowName : trimmed(den->patterns[0]));
}

int currencyDigits(std::string_view code) {
  static const char* const kZero[] = {"AFN", "ALL", "BIF", "CLP", "COP", "DJF", "GNF", "HUF", "IDR", "IQD",
                                      "IRR", "ISK", "JPY", "KMF", "KPW", "KRW", "LAK", "LBP", "MGA", "MMK",
                                      "PKR", "PYG", "RSD", "RWF", "SLL", "SOS", "SYP", "UGX", "VND", "VUV",
                                      "XAF", "XOF", "XPF", "YER", "ESP", "ITL", "BYR", "ADP", "TRL", "UYI"};
  static const char* const kThree[] = {"BHD", "JOD", "KWD", "LYD", "OMR", "TND"};
  for (const char* c : kZero)
    if (code == c) return 0;
  for (const char* c : kThree)
    if (code == c) return 3;
  return 2;
}

bool isWellFormedCurrencyCode(std::string_view code) { return code.size() == 3 && isAsciiAlpha(code); }

std::string currencySymbol(std::string_view code, bool narrow) {
  const CurrencyData* c = findCurrency(code);
  if (!c) return std::string(code);
  return narrow ? c->narrow : c->symbol;
}

std::string currencyLongName(std::string_view code, bool plural) {
  const CurrencyData* c = findCurrency(code);
  if (!c) return std::string(code);
  return plural ? c->other : c->one;
}

const char* currencyDisplayName(std::string_view code) {
  const CurrencyData* c = findCurrency(code);
  return c && c->display != c->code ? c->display.c_str() : nullptr;
}

std::vector<std::string> knownCurrencies() {
  std::vector<std::string> out;
  for (const CurrencyData& c : currencies()) out.push_back(c.code);
  return out;
}

// CLDR en plural rules (plurals.xml, ordinals.xml) over the operands of a
// formatted decimal (UTS #35 §5.1.1): one: i = 1 and v = 0; ordinals one:
// n % 10 = 1 and n % 100 != 11, two: n % 10 = 2 and n % 100 != 12, few:
// n % 10 = 3 and n % 100 != 13.
const char* pluralCategory(std::string_view formatted, bool ordinal) {
  if (!formatted.empty() && (formatted[0] == '-' || formatted[0] == '+')) formatted.remove_prefix(1);
  size_t dot = formatted.find('.');
  std::string_view integer = formatted.substr(0, dot);
  std::string_view fraction = dot == std::string_view::npos ? std::string_view() : formatted.substr(dot + 1);
  if (integer.empty() || !isAsciiDigits(integer) || !isAsciiDigits(fraction)) return "other";
  size_t nz = integer.find_first_not_of('0');
  integer = nz == std::string_view::npos ? std::string_view("0") : integer.substr(nz);
  if (!ordinal) return integer == "1" && fraction.empty() ? "one" : "other";
  if (fraction.find_first_not_of('0') != std::string_view::npos) return "other";
  int last = integer.back() - '0';
  int tens = integer.size() > 1 ? integer[integer.size() - 2] - '0' : 0;
  if (tens == 1) return "other";
  return last == 1 ? "one" : last == 2 ? "two" : last == 3 ? "few" : "other";
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
