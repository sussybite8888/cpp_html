// Intl.DateTimeFormat (ECMA-402 §11) for en-US and the Gregorian calendar:
// CreateDateTimeFormat (§11.1.2) with ToDateTimeOptions-style defaults,
// the CLDR en date/time styles, ICU's DateTimePatternGenerator matching
// (getBestPattern: skeleton distance, field-width adjustment, appendItems,
// date-time glue) over the CLDR en availableFormats, FormatDateTimePattern
// (§11.5.5) with time zones, and formatRange (§11.5.9-§11.5.11) with ICU's
// en interval patterns. Chrome parity over the spec's abstract formats.
// Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include "js/intl/intl_internal.h"
#include "js/intl/time_zone.h"
#include "js/realm.h"
#include "js/runtime.h"

namespace web::js::intl {

namespace {

// --- pattern fields (ICU UDateTimePatternField order) ---------------------------------------

enum Field { kEra, kYear, kQuarter, kMonth, kWeekOfYear, kWeekOfMonth, kWeekday, kDayOfYear, kDowInMonth, kDay,
             kDayPeriod, kHour, kMinute, kSecond, kFraction, kZone, kFieldCount };
constexpr int kDateMask = (1 << kDayPeriod) - 1;
constexpr int kTimeMask = ((1 << kFieldCount) - 1) & ~kDateMask;

// ICU dtTypes: pattern character, field, type, minimum length. Numeric types
// are positive (the length is added); text widths are negative.
constexpr int kNarrow = -0x101, kShorter = -0x102, kShort = -0x103, kLong = -0x104, kNumeric = 0x100, kDelta = 0x10;
struct Row {
  char ch;
  int field;
  int type;
  int minLen;
};
const Row kRows[] = {
    {'G', kEra, kShort, 1},        {'G', kEra, kLong, 4},          {'G', kEra, kNarrow, 5},
    {'y', kYear, kNumeric, 1},     {'Y', kYear, kNumeric + kDelta, 1}, {'Q', kQuarter, kNumeric, 1},
    {'Q', kQuarter, kShort, 3},    {'Q', kQuarter, kLong, 4},      {'M', kMonth, kNumeric, 1},
    {'M', kMonth, kShort, 3},      {'M', kMonth, kLong, 4},        {'M', kMonth, kNarrow, 5},
    {'L', kMonth, kNumeric + kDelta, 1}, {'L', kMonth, kShort - kDelta, 3}, {'L', kMonth, kLong - kDelta, 4},
    {'L', kMonth, kNarrow - kDelta, 5}, {'w', kWeekOfYear, kNumeric, 1}, {'W', kWeekOfMonth, kNumeric, 1},
    {'E', kWeekday, kShort, 1},    {'E', kWeekday, kLong, 4},      {'E', kWeekday, kNarrow, 5},
    {'E', kWeekday, kShorter, 6},  {'c', kWeekday, kNumeric + 2 * kDelta, 1}, {'c', kWeekday, kShort - 2 * kDelta, 3},
    {'c', kWeekday, kLong - 2 * kDelta, 4}, {'c', kWeekday, kNarrow - 2 * kDelta, 5},
    {'e', kWeekday, kNumeric + kDelta, 1}, {'e', kWeekday, kShort - kDelta, 3}, {'e', kWeekday, kLong - kDelta, 4},
    {'e', kWeekday, kNarrow - kDelta, 5}, {'D', kDayOfYear, kNumeric, 1}, {'F', kDowInMonth, kNumeric, 1},
    {'d', kDay, kNumeric, 1},      {'a', kDayPeriod, kShort, 1},   {'a', kDayPeriod, kLong, 4},
    {'a', kDayPeriod, kNarrow, 5}, {'B', kDayPeriod, kShort - 3 * kDelta, 1}, {'B', kDayPeriod, kLong - 3 * kDelta, 4},
    {'B', kDayPeriod, kNarrow - 3 * kDelta, 5}, {'H', kHour, kNumeric + 10 * kDelta, 1},
    {'k', kHour, kNumeric + 11 * kDelta, 1}, {'h', kHour, kNumeric, 1}, {'K', kHour, kNumeric + kDelta, 1},
    {'m', kMinute, kNumeric, 1},   {'s', kSecond, kNumeric, 1},    {'S', kFraction, kNumeric + kDelta, 1},
    {'v', kZone, kShort - 2 * kDelta, 1}, {'v', kZone, kLong - 2 * kDelta, 4}, {'z', kZone, kShort, 1},
    {'z', kZone, kLong, 4},        {'O', kZone, kShort - kDelta, 1}, {'O', kZone, kLong - kDelta, 4},
};

// ICU getCanonicalIndex: the last row of `ch` whose minimum length fits.
const Row* findRow(char ch, int len) {
  const Row* best = nullptr;
  for (const Row& r : kRows)
    if (r.ch == ch && r.minLen <= len) best = &r;
  if (!best)
    for (const Row& r : kRows)
      if (r.ch == ch) return &r;
  return best;
}

struct Token {
  bool literal;
  std::string text;  // literal text (unquoted), or the field letters
};

// Splits an LDML pattern into fields and literal runs ('quoted' text, '' = ').
std::vector<Token> tokenize(std::string_view p) {
  std::vector<Token> out;
  auto addLiteral = [&](const std::string& s) {
    if (!out.empty() && out.back().literal) out.back().text += s;
    else out.push_back({true, s});
  };
  for (size_t i = 0; i < p.size();) {
    char c = p[i];
    if (c == '\'') {
      if (i + 1 < p.size() && p[i + 1] == '\'') {
        addLiteral("'");
        i += 2;
        continue;
      }
      size_t end = i + 1;
      std::string lit;
      while (end < p.size()) {
        if (p[end] == '\'') {
          if (end + 1 < p.size() && p[end + 1] == '\'') {
            lit += '\'';
            end += 2;
            continue;
          }
          break;
        }
        lit += p[end++];
      }
      addLiteral(lit);
      i = end + 1;
    } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
      size_t end = i;
      while (end < p.size() && p[end] == c) ++end;
      out.push_back({false, std::string(p.substr(i, end - i))});
      i = end;
    } else {
      size_t len = 1;
      while (i + len < p.size() && (static_cast<unsigned char>(p[i + len]) & 0xC0) == 0x80) ++len;
      addLiteral(std::string(p.substr(i, len)));
      i += len;
    }
  }
  return out;
}

std::string quoteLiteral(const std::string& s) {
  bool needs = false;
  for (char c : s) needs = needs || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\'';
  if (!needs) return s;
  std::string out = "'";
  for (char c : s) out += c == '\'' ? std::string("''") : std::string(1, c);
  return out + "'";
}

std::string untokenize(const std::vector<Token>& tokens) {
  std::string out;
  for (const Token& t : tokens) out += t.literal ? quoteLiteral(t.text) : t.text;
  return out;
}

// DateTimeMatcher's skeleton (ICU dtptngen.cpp): per field the character,
// length and distance type.
struct Skeleton {
  char ch[kFieldCount] = {};
  int len[kFieldCount] = {};
  int type[kFieldCount] = {};
  int mask() const {
    int m = 0;
    for (int i = 0; i < kFieldCount; ++i)
      if (type[i]) m |= 1 << i;
    return m;
  }
  char firstChar() const {
    for (int i = 0; i < kFieldCount; ++i)
      if (type[i]) return ch[i];
    return 0;
  }
  std::string key() const {
    std::string k;
    for (int i = 0; i < kFieldCount; ++i)
      if (type[i]) k += std::string(len[i], ch[i]);
    return k;
  }
};

Skeleton makeSkeleton(std::string_view text) {
  Skeleton s;
  for (const Token& t : tokenize(text)) {
    if (t.literal) continue;
    const Row* row = findRow(t.text[0], static_cast<int>(t.text.size()));
    if (!row) continue;
    int len = static_cast<int>(t.text.size());
    s.ch[row->field] = t.text[0];
    s.len[row->field] = len;
    s.type[row->field] = row->type > 0 ? row->type + len : row->type;
  }
  // ICU #20739: minutes with fractional seconds force seconds.
  if (s.type[kMinute] && s.type[kFraction] && !s.type[kSecond]) {
    s.ch[kSecond] = 's';
    s.len[kSecond] = 1;
    s.type[kSecond] = kNumeric + 1;
  }
  // ICU #13183: 12-hour skeletons imply the default day period "a";
  // 24-hour skeletons ignore one.
  if (s.type[kHour]) {
    if (s.ch[kHour] == 'h' || s.ch[kHour] == 'K') {
      if (!s.type[kDayPeriod]) {
        s.ch[kDayPeriod] = 'a';
        s.len[kDayPeriod] = 1;
        s.type[kDayPeriod] = kShort;
      }
    } else {
      s.ch[kDayPeriod] = 0;
      s.len[kDayPeriod] = 0;
      s.type[kDayPeriod] = 0;
    }
  }
  return s;
}

struct Entry {
  Skeleton skeleton;
  std::string pattern;
  bool specified;  // the skeleton came from availableFormats (adjustment rule 2)
  int order;
};

// The CLDR en Gregorian availableFormats (skeleton, pattern).
const char* const kAvailableFormats[][2] = {
    {"Bh", "h B"},           {"Bhm", "h:mm B"},         {"Bhms", "h:mm:ss B"},     {"E", "ccc"},
    {"EBhm", "E h:mm B"},    {"EBhms", "E h:mm:ss B"},  {"Ed", "d E"},             {"Eh", "E h a"},           {"Ehm", "E h:mm a"},
    {"EHm", "E HH:mm"},      {"Ehms", "E h:mm:ss a"},   {"EHms", "E HH:mm:ss"},    {"Gy", "y G"},
    {"GyM", "M/y G"},        {"GyMd", "M/d/y G"},       {"GyMEd", "E, M/d/y G"},   {"GyMMM", "MMM y G"},      {"GyMMMd", "MMM d, y G"},  {"GyMMMEd", "E, MMM d, y G"},
    {"H", "HH"},             {"Hm", "HH:mm"},           {"Hms", "HH:mm:ss"},       {"Hmsv", "HH:mm:ss v"},
    {"Hmv", "HH:mm v"},      {"M", "L"},                {"MEd", "E, M/d"},         {"MMM", "LLL"},
    {"MMMEd", "E, MMM d"},   {"MMMMd", "MMMM d"},       {"MMMd", "MMM d"},         {"Md", "M/d"},
    {"d", "d"},              {"h", "h a"},              {"hm", "h:mm a"},          {"hms", "h:mm:ss a"},
    {"hmsv", "h:mm:ss a v"}, {"hmv", "h:mm a v"},       {"hv", "h a v"},           {"Hv", "HH v"},       {"ms", "mm:ss"},           {"y", "y"},
    {"yM", "M/y"},           {"yMEd", "E, M/d/y"},      {"yMMM", "MMM y"},         {"yMMMEd", "E, MMM d, y"},
    {"yMMMM", "MMMM y"},     {"yMMMd", "MMM d, y"},     {"yMd", "M/d/y"},          {"yQQQ", "QQQ y"},
    {"yQQQQ", "QQQQ y"},
};
// The en date and time format styles (ICU adds them to the generator too).
const char* const kDateStyles[] = {"EEEE, MMMM d, y", "MMMM d, y", "MMM d, y", "M/d/yy"};
const char* const kTimeStyles[] = {"h:mm:ss a zzzz", "h:mm:ss a z", "h:mm:ss a", "h:mm a"};

int bucketOf(char c) { return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? 26 + c - 'a' : 52; }

// The generator's pattern map in ICU's iteration order: buckets by the
// first skeleton character (A-Z, a-z), insertion order within a bucket
// (canonical items, the style patterns, then availableFormats, which
// replace an entry with the same skeleton in place).
const std::vector<Entry>& patternMap() {
  static const std::vector<Entry>* map = [] {
    auto* entries = new std::vector<Entry>();
    auto add = [&](std::string_view skeleton, std::string_view pattern, bool specified, bool override) {
      Skeleton s = makeSkeleton(skeleton);
      for (Entry& e : *entries) {
        if (e.skeleton.key() == s.key()) {
          if (override) {
            e.pattern = std::string(pattern);
            e.specified = specified;
            e.skeleton = s;
          }
          return;
        }
      }
      entries->push_back({s, std::string(pattern), specified, static_cast<int>(entries->size())});
    };
    for (const char* c : {"G", "y", "Q", "M", "w", "W", "E", "D", "F", "d", "a", "H", "m", "s", "S", "v"})
      add(c, c, false, false);
    for (const char* p : kDateStyles) add(p, p, false, false);
    for (const char* p : kTimeStyles) add(p, p, false, false);
    for (const auto& f : kAvailableFormats) add(f[0], f[1], true, true);
    std::stable_sort(entries->begin(), entries->end(), [](const Entry& a, const Entry& b) {
      return bucketOf(a.skeleton.firstChar()) < bucketOf(b.skeleton.firstChar());
    });
    return entries;
  }();
  return *map;
}

struct Match {
  const Entry* entry = nullptr;
  int missing = 0;
  int extra = 0;
};

// DateTimeMatcher::getDistance + DateTimePatternGenerator::getBestRaw.
Match getBestRaw(const Skeleton& req, int includeMask) {
  Match best;
  int bestDistance = 0x7fffffff;
  int bestMissing = -1;
  for (const Entry& e : patternMap()) {
    int distance = 0, missing = 0, extra = 0;
    for (int i = 0; i < kFieldCount; ++i) {
      int mine = (includeMask & (1 << i)) ? req.type[i] : 0;
      int other = e.skeleton.type[i];
      if (mine == other) continue;
      if (mine == 0) {
        distance += 0x10000;
        extra |= 1 << i;
      } else if (other == 0) {
        distance += 0x1000;
        missing |= 1 << i;
      } else {
        distance += std::abs(mine - other);
      }
    }
    if (distance < bestDistance || (distance == bestDistance && bestMissing < missing)) {
      bestDistance = distance;
      bestMissing = missing;
      best = {&e, missing, extra};
      if (distance == 0) break;
    }
  }
  return best;
}

// DateTimePatternGenerator::adjustFieldTypes with
// UDATPG_MATCH_HOUR_FIELD_LENGTH (what V8 passes).
std::string adjustFieldTypes(const std::string& pattern, const Entry* matched, const Skeleton& req, bool fixFraction) {
  std::vector<Token> tokens = tokenize(pattern);
  for (Token& t : tokens) {
    if (t.literal) continue;
    char c = t.text[0];
    int len = static_cast<int>(t.text.size());
    const Row* row = findRow(c, len);
    if (!row) continue;
    int field = row->field;
    if (fixFraction && field == kSecond) {
      t.text += "'.'" + std::string(req.len[kFraction], 'S');
      continue;
    }
    if (!req.type[field]) continue;
    char reqChar = req.ch[field];
    int reqLen = req.len[field];
    if (reqChar == 'E' && reqLen < 3) reqLen = 3;
    int adjLen = reqLen;
    if (field == kMinute || field == kSecond) {
      adjLen = len;
    } else if (matched && matched->specified && reqChar != 'c' && reqChar != 'e') {
      int skelLen = matched->skeleton.len[field];
      bool patNumeric = row->type > 0;
      bool skelNumeric = matched->skeleton.type[field] > 0;
      if (skelLen == reqLen || patNumeric != skelNumeric) adjLen = len;
    }
    char out = (field != kHour && field != kMonth && field != kWeekday && (field != kYear || reqChar == 'Y')) ? reqChar : c;
    if (out == 'E' && adjLen < 3) out = 'e';
    t.text = std::string(adjLen, out);
  }
  // The fractional seconds literal is re-tokenized as a quoted '.'.
  std::string s = untokenize(tokens);
  size_t q;
  while ((q = s.find("''.''")) != std::string::npos) s.replace(q, 5, "'.'");
  return s;
}

int topBit(int mask) {
  int top = -1;
  for (int i = 0; i < kFieldCount; ++i)
    if (mask & (1 << i)) top = i;
  return top;
}

// CLDR en appendItems; fields without one use ICU's "{0} ├{2}: {1}┤".
std::string appendItem(int field, const std::string& base, const std::string& addition) {
  static const char* const kNames[] = {"era",    "year",   "quarter",     "month",  "week",   "week",
                                       "day of the week", "", "", "day", "AM/PM", "hour",
                                       "minute", "second", "",            "time zone"};
  std::string name = kNames[field];
  if (field == kFraction) name = "F14";
  bool simple = field == kEra || field == kYear || field == kWeekday || field == kZone;
  if (simple) return base + " " + addition;
  std::string quoted = "'" + name + "'";
  if (field == kDayPeriod || field == kFraction || field == kDayOfYear || field == kDowInMonth)
    return base + " \xE2\x94\x9C" + quoted + ": " + addition + "\xE2\x94\xA4";
  return base + " (" + quoted + ": " + addition + ")";
}

// DateTimePatternGenerator::getBestAppending.
std::string getBestAppending(const Skeleton& req, int missingFields) {
  if (!missingFields) return std::string();
  Match m = getBestRaw(req, missingFields);
  std::string result = adjustFieldTypes(m.entry->pattern, m.entry, req, false);
  if (!m.missing && !m.extra) return result;
  const Entry* first = m.entry;
  int missing = m.missing;
  int lastMissing = 0;
  constexpr int kSecondAndFraction = (1 << kSecond) | (1 << kFraction);
  while (missing) {
    if (lastMissing == missing) break;
    if ((missing & kSecondAndFraction) == (1 << kFraction) &&
        (missingFields & kSecondAndFraction) == kSecondAndFraction) {
      result = adjustFieldTypes(result, first, req, true);
      missing &= ~(1 << kFraction);
      continue;
    }
    int starting = missing;
    Match next = getBestRaw(req, missing);
    std::string temp = adjustFieldTypes(next.entry->pattern, next.entry, req, false);
    int top = topBit(starting & ~next.missing);
    if (top >= 0) result = appendItem(top, result, temp);
    lastMissing = next.missing;  // ICU: a field that cannot be appended ends the loop
    missing = next.missing;
  }
  return result;
}

struct GeneratedPattern {
  std::string date;  // the date part (empty if none)
  std::string time;  // the time part (empty if none)
  std::string glue;  // "{1}, {0}" or "{1} 'at' {0}" when both exist
  std::string full;
};

std::string applyGlue(const std::string& glue, const std::string& date, const std::string& time) {
  std::string out = glue;
  size_t one = out.find("{1}");
  if (one != std::string::npos) out.replace(one, 3, date);
  size_t zero = out.find("{0}");
  if (zero != std::string::npos) out.replace(zero, 3, time);
  return out;
}

// DateTimePatternGenerator::getBestPattern.
GeneratedPattern getBestPattern(const std::string& skeletonText) {
  Skeleton req = makeSkeleton(skeletonText);
  GeneratedPattern g;
  Match m = getBestRaw(req, -1);
  if (!m.missing && !m.extra) {
    g.full = adjustFieldTypes(m.entry->pattern, m.entry, req, false);
    return g;
  }
  int needed = req.mask();
  g.date = getBestAppending(req, needed & kDateMask);
  g.time = getBestAppending(req, needed & kTimeMask);
  if (g.date.empty() || g.time.empty()) {
    g.full = g.date.empty() ? g.time : g.date;
    g.date.clear();
    g.time.clear();
    return g;
  }
  bool longMonth = req.len[kMonth] == 4 && req.ch[kMonth] != 0;
  g.glue = longMonth ? "{1} 'at' {0}" : "{1}, {0}";
  g.full = applyGlue(g.glue, g.date, g.time);
  return g;
}

// --- calendar arithmetic --------------------------------------------------------------------

struct LocalTime {
  int64_t year;  // proleptic Gregorian, astronomical (0 = 1 BC)
  int month;     // 1-12
  int day;
  int weekday;  // 0 = Sunday
  int hour, minute, second, millisecond;
  bool valid = true;
};

LocalTime toLocal(double t, const std::string& zone) {
  LocalTime lt;
  double local = t + zoneOffsetAt(zone, t).seconds * 1000.0;
  int64_t ms = static_cast<int64_t>(std::floor(local));
  int64_t days = ms >= 0 ? ms / 86400000 : -((-ms + 86400000 - 1) / 86400000);
  int64_t msOfDay = ms - days * 86400000;
  lt.weekday = static_cast<int>(((days % 7) + 11) % 7);  // 1970-01-01 was a Thursday
  int64_t z = days + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  lt.day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  lt.month = static_cast<int>(mp + (mp < 10 ? 3 : -9));
  lt.year = yoe + era * 400 + (lt.month <= 2);
  lt.hour = static_cast<int>(msOfDay / 3600000);
  lt.minute = static_cast<int>(msOfDay / 60000 % 60);
  lt.second = static_cast<int>(msOfDay / 1000 % 60);
  lt.millisecond = static_cast<int>(msOfDay % 1000);
  return lt;
}

const char* const kMonthsLong[] = {"January", "February", "March",     "April",   "May",      "June",
                                   "July",    "August",   "September", "October", "November", "December"};
const char* const kMonthsShort[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const char* const kWeekdaysLong[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* const kWeekdaysShort[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
const char* const kWeekdaysShorter[] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};

std::string padded(int64_t value, int width) {
  std::string s = std::to_string(value < 0 ? -value : value);
  if (static_cast<int>(s.size()) < width) s.insert(0, width - s.size(), '0');
  return value < 0 ? "-" + s : s;
}

// CLDR en flexible day periods (dayPeriods format, "B"): morning1 06-12 is
// "in the morning" from midnight (Chrome), noon, afternoon1 12-18,
// evening1 18-21, night1 21-24.
std::string flexibleDayPeriod(const LocalTime& lt, int width, bool hasMinute, bool hasSecond) {
  bool noon = lt.hour == 12 && (lt.minute == 0 || !hasMinute) && (lt.second == 0 || !hasSecond);
  if (noon) return width == 5 ? "n" : "noon";
  if (lt.hour < 12) return "in the morning";
  if (lt.hour < 18) return "in the afternoon";
  if (lt.hour < 21) return "in the evening";
  return "at night";
}

struct DateTimeConfig {
  std::string locale = "en-US";
  std::string calendar = "gregory";
  std::string numberingSystem = "latn";
  std::string timeZone = "UTC";
  std::string hourCycle;  // h11 h12 h23 h24, or empty when no hour is shown
  std::string dateStyle, timeStyle;
  GeneratedPattern pattern;
};

// FormatDateTimePattern (§11.5.5) over an LDML pattern.
Parts formatPattern(const DateTimeConfig& c, const std::string& pattern, double t) {
  LocalTime lt = toLocal(t, c.timeZone);
  std::vector<Token> tokens = tokenize(pattern);
  bool hasMinute = false, hasSecond = false;
  for (const Token& tok : tokens) {
    if (tok.literal) continue;
    hasMinute = hasMinute || tok.text[0] == 'm';
    hasSecond = hasSecond || tok.text[0] == 's';
  }
  Parts parts;
  auto literal = [&](const std::string& s) {
    if (!parts.empty() && parts.back().type == "literal") parts.back().value += s;
    else parts.push_back({"literal", s, "", ""});
  };
  int64_t eraYear = lt.year > 0 ? lt.year : 1 - lt.year;
  for (const Token& tok : tokens) {
    if (tok.literal) {
      literal(tok.text);
      continue;
    }
    char ch = tok.text[0];
    int n = static_cast<int>(tok.text.size());
    switch (ch) {
      case 'G':
        parts.push_back({"era", n == 4 ? (lt.year > 0 ? "Anno Domini" : "Before Christ") : n == 5 ? (lt.year > 0 ? "A" : "B") : (lt.year > 0 ? "AD" : "BC"), "", ""});
        break;
      case 'y':
      case 'Y':
        parts.push_back({"year", n == 2 ? padded(eraYear % 100, 2) : padded(eraYear, n), "", ""});
        break;
      case 'M':
      case 'L':
        parts.push_back({"month",
                         n <= 2 ? padded(lt.month, n) : n == 3 ? kMonthsShort[lt.month - 1] : n == 4 ? kMonthsLong[lt.month - 1] : std::string(1, kMonthsLong[lt.month - 1][0]),
                         "", ""});
        break;
      case 'E':
      case 'c':
      case 'e':
        parts.push_back({"weekday",
                         n == 4 ? kWeekdaysLong[lt.weekday] : n == 5 ? std::string(1, kWeekdaysLong[lt.weekday][0]) : n == 6 ? kWeekdaysShorter[lt.weekday] : kWeekdaysShort[lt.weekday],
                         "", ""});
        break;
      case 'd':
        parts.push_back({"day", padded(lt.day, n), "", ""});
        break;
      case 'a':
        parts.push_back({"dayPeriod", n == 5 ? (lt.hour < 12 ? "a" : "p") : (lt.hour < 12 ? "AM" : "PM"), "", ""});
        break;
      case 'B':
        parts.push_back({"dayPeriod", flexibleDayPeriod(lt, n, hasMinute, hasSecond), "", ""});
        break;
      case 'h':
        parts.push_back({"hour", padded(lt.hour % 12 == 0 ? 12 : lt.hour % 12, n), "", ""});
        break;
      case 'H':
        parts.push_back({"hour", padded(lt.hour, n), "", ""});
        break;
      case 'K':
        parts.push_back({"hour", padded(lt.hour % 12, n), "", ""});
        break;
      case 'k':
        parts.push_back({"hour", padded(lt.hour == 0 ? 24 : lt.hour, n), "", ""});
        break;
      case 'm':
        parts.push_back({"minute", padded(lt.minute, n), "", ""});
        break;
      case 's':
        parts.push_back({"second", padded(lt.second, n), "", ""});
        break;
      case 'S': {
        std::string ms = padded(lt.millisecond, 3);
        ms = n <= 3 ? ms.substr(0, n) : ms + std::string(n - 3, '0');
        parts.push_back({"fractionalSecond", ms, "", ""});
        break;
      }
      case 'z':
      case 'v':
      case 'O': {
        const char* style = ch == 'z' ? (n >= 4 ? "long" : "short")
                            : ch == 'v' ? (n >= 4 ? "longGeneric" : "shortGeneric")
                                        : (n >= 4 ? "longOffset" : "shortOffset");
        parts.push_back({"timeZoneName", timeZoneDisplayName(c.timeZone, style, t), "", ""});
        break;
      }
      default:
        literal(tok.text);
    }
  }
  return parts;
}

// V8's ReplaceHourCycleInPattern: the hour letters follow [[HourCycle]];
// 24-hour cycles drop the day period and the space before it.
std::string applyHourCycle(const std::string& pattern, const std::string& hc) {
  if (hc.empty()) return pattern;
  char target = hc == "h11" ? 'K' : hc == "h12" ? 'h' : hc == "h23" ? 'H' : 'k';
  bool twentyFour = target == 'H' || target == 'k';
  std::vector<Token> tokens = tokenize(pattern);
  std::vector<Token> out;
  for (Token& t : tokens) {
    if (!t.literal && (t.text[0] == 'h' || t.text[0] == 'H' || t.text[0] == 'k' || t.text[0] == 'K')) {
      t.text = std::string(t.text.size(), target);
    } else if (!t.literal && twentyFour && (t.text[0] == 'a' || t.text[0] == 'b' || t.text[0] == 'B')) {
      if (!out.empty() && out.back().literal) {
        std::string& lit = out.back().text;
        while (!lit.empty() && lit.back() == ' ') lit.pop_back();
        if (lit.empty()) out.pop_back();
      }
      continue;
    }
    out.push_back(t);
  }
  return untokenize(out);
}

struct DateTimeFormatData final : Object {
  DateTimeConfig config;
};

// The component options of table 16 (§11.1.2 step 36).
struct ComponentOption {
  const char* name;
  std::initializer_list<const char*> values;
};
const ComponentOption kComponents[] = {
    {"weekday", {"narrow", "short", "long"}},
    {"era", {"narrow", "short", "long"}},
    {"year", {"2-digit", "numeric"}},
    {"month", {"2-digit", "numeric", "narrow", "short", "long"}},
    {"day", {"2-digit", "numeric"}},
    {"dayPeriod", {"narrow", "short", "long"}},
    {"hour", {"2-digit", "numeric"}},
    {"minute", {"2-digit", "numeric"}},
    {"second", {"2-digit", "numeric"}},
    {"fractionalSecondDigits", {}},
    {"timeZoneName", {"short", "long", "shortOffset", "longOffset", "shortGeneric", "longGeneric"}},
};

// CreateDateTimeFormat (§11.1.2). required: "any" / "date" / "time";
// defaults: "date" / "time" / "all".
bool createDateTimeFormat(JSContext* ctx, DateTimeConfig& c, JSValueConst locales, JSValueConst optionsArg,
                          const char* required, const char* defaults) {
  std::vector<std::string> requested;
  if (!canonicalizeLocaleList(ctx, locales, requested)) return false;
  JSValue options = coerceOptionsToObject(ctx, optionsArg);
  if (JS_IsException(options)) return false;
  auto fail = [&] {
    JS_FreeValue(ctx, options);
    return false;
  };
  std::string matcher;
  std::optional<std::string> calendar, nu;
  int hour12 = -1;
  std::string hourCycleOption;
  if (!getStringOption(ctx, options, "localeMatcher", {"lookup", "best fit"}, "best fit", matcher) ||
      !getAnyStringOption(ctx, options, "calendar", calendar))
    return fail();
  if (calendar && !isUnicodeType(*calendar)) {
    JS_ThrowRangeError(ctx, "Invalid calendar : %s", calendar->c_str());
    return fail();
  }
  if (!getAnyStringOption(ctx, options, "numberingSystem", nu)) return fail();
  if (nu && !isUnicodeType(*nu)) {
    JS_ThrowRangeError(ctx, "Invalid numberingSystem : %s", nu->c_str());
    return fail();
  }
  if (!getBoolOption(ctx, options, "hour12", hour12) ||
      !getStringOption(ctx, options, "hourCycle", {"h11", "h12", "h23", "h24"}, "", hourCycleOption))
    return fail();
  if (hour12 >= 0) hourCycleOption.clear();
  ResolvedLocale r = resolveLocale(requested, {{"ca", calendar.value_or(""), {"gregory", "iso8601"}},
                                               {"hc", hourCycleOption, {"h12", "h11", "h23", "h24"}},
                                               {"nu", nu.value_or(""), {"latn"}}});
  c.locale = r.locale;
  c.calendar = r.values["ca"];
  c.numberingSystem = r.values["nu"];
  // The hc keyword does not survive an hour12 option (§11.1.2 step 6.b).
  std::optional<LanguageTag> resolvedTag = parseLanguageTag(c.locale);
  bool hcFromLocale = resolvedTag && resolvedTag->keyword("hc");
  if (hour12 >= 0 && resolvedTag && resolvedTag->keyword("hc")) {
    resolvedTag->setKeyword("hc", "");
    std::vector<std::pair<std::string, std::string>> kept;
    for (auto& kv : resolvedTag->keywords)
      if (kv.first != "hc") kept.push_back(kv);
    resolvedTag->keywords = kept;
    c.locale = resolvedTag->toString();
    hcFromLocale = false;
  }
  // Time zone (§11.1.2 steps 29-35).
  JSValue tz = JS_GetPropertyStr(ctx, options, "timeZone");
  if (JS_IsException(tz)) return fail();
  if (JS_IsUndefined(tz)) {
    c.timeZone = defaultTimeZone();
  } else {
    std::string name;
    bool ok = toUtf8Checked(ctx, tz, name);
    JS_FreeValue(ctx, tz);
    tz = JS_UNDEFINED;
    if (!ok) return fail();
    std::optional<std::string> canonical = canonicalizeTimeZone(name);
    if (!canonical) {
      JS_ThrowRangeError(ctx, "Invalid time zone specified: %s", name.c_str());
      return fail();
    }
    c.timeZone = *canonical;
  }
  JS_FreeValue(ctx, tz);
  // Components.
  std::string comp[11];
  int fractional = -1;
  for (int i = 0; i < 11; ++i) {
    if (i == 9) {
      if (!getNumberOption(ctx, options, "fractionalSecondDigits", 1, 3, -1, fractional)) return fail();
      continue;
    }
    if (!getStringOption(ctx, options, kComponents[i].name, kComponents[i].values, "", comp[i])) return fail();
  }
  std::string formatMatcher;
  if (!getStringOption(ctx, options, "formatMatcher", {"basic", "best fit"}, "best fit", formatMatcher) ||
      !getStringOption(ctx, options, "dateStyle", {"full", "long", "medium", "short"}, "", c.dateStyle) ||
      !getStringOption(ctx, options, "timeStyle", {"full", "long", "medium", "short"}, "", c.timeStyle))
    return fail();
  JS_FreeValue(ctx, options);
  bool anyComponent = fractional >= 0;
  for (const std::string& s : comp) anyComponent = anyComponent || !s.empty();
  // The hour cycle (§11.1.2 steps 40-44; V8: hour12 false is h23 in en).
  std::string hc = "h12";
  if (hour12 == 1) hc = "h12";
  else if (hour12 == 0) hc = "h23";
  else if (!hourCycleOption.empty()) hc = hourCycleOption;
  else if (hcFromLocale) hc = r.values["hc"];
  if (!c.dateStyle.empty() || !c.timeStyle.empty()) {
    if (anyComponent) {
      JS_ThrowTypeError(ctx, "Can't set option %s when dateStyle or timeStyle is used",
                        fractional >= 0 ? "fractionalSecondDigits" : "a date-time component");
      return false;
    }
    static const char* const kStyles[] = {"full", "long", "medium", "short"};
    auto styleIndex = [](const std::string& s) {
      for (int i = 0; i < 4; ++i)
        if (s == kStyles[i]) return i;
      return -1;
    };
    int ds = styleIndex(c.dateStyle), ts = styleIndex(c.timeStyle);
    if (ts >= 0) c.pattern.time = applyHourCycle(kTimeStyles[ts], hc);
    if (ds >= 0) c.pattern.date = kDateStyles[ds];
    if (ds >= 0 && ts >= 0) {
      c.pattern.glue = ds <= 1 ? "{1} 'at' {0}" : "{1}, {0}";
      c.pattern.full = applyGlue(c.pattern.glue, c.pattern.date, c.pattern.time);
    } else {
      c.pattern.full = ds >= 0 ? c.pattern.date : c.pattern.time;
      c.pattern.date.clear();
      c.pattern.time.clear();
    }
    c.hourCycle = ts >= 0 ? hc : "";
    return true;
  }
  // ToDateTimeOptions-style defaults (§11.1.2 steps 45-48).
  bool needDefaults = true;
  bool wantDate = std::strcmp(required, "time") != 0;
  bool wantTime = std::strcmp(required, "date") != 0;
  if (wantDate && (!comp[0].empty() || !comp[2].empty() || !comp[3].empty() || !comp[4].empty())) needDefaults = false;
  if (wantTime && (!comp[5].empty() || !comp[6].empty() || !comp[7].empty() || !comp[8].empty() || fractional >= 0))
    needDefaults = false;
  if (needDefaults && (std::strcmp(defaults, "date") == 0 || std::strcmp(defaults, "all") == 0))
    comp[2] = comp[3] = comp[4] = "numeric";
  if (needDefaults && (std::strcmp(defaults, "time") == 0 || std::strcmp(defaults, "all") == 0))
    comp[6] = comp[7] = comp[8] = "numeric";
  // The skeleton V8 builds (JSDateTimeFormat::New, kPatternMap).
  std::string skeleton;
  auto width = [](const std::string& v, const char* narrow, const char* shortW, const char* longW) {
    return v == "narrow" ? narrow : v == "short" ? shortW : longW;
  };
  if (!comp[0].empty()) skeleton += width(comp[0], "EEEEE", "EEE", "EEEE");
  if (!comp[1].empty()) skeleton += width(comp[1], "GGGGG", "G", "GGGG");
  if (!comp[2].empty()) skeleton += comp[2] == "2-digit" ? "yy" : "y";
  if (!comp[3].empty()) {
    const std::string& m = comp[3];
    skeleton += m == "2-digit" ? "MM" : m == "numeric" ? "M" : m == "narrow" ? "MMMMM" : m == "short" ? "MMM" : "MMMM";
  }
  if (!comp[4].empty()) skeleton += comp[4] == "2-digit" ? "dd" : "d";
  if (!comp[5].empty()) skeleton += width(comp[5], "BBBBB", "B", "BBBB");
  char hourChar = hc == "h11" ? 'K' : hc == "h23" ? 'H' : hc == "h24" ? 'k' : 'h';
  if (!comp[6].empty()) skeleton += std::string(comp[6] == "2-digit" ? 2 : 1, hourChar);
  if (!comp[7].empty()) skeleton += comp[7] == "2-digit" ? "mm" : "m";
  if (!comp[8].empty()) skeleton += comp[8] == "2-digit" ? "ss" : "s";
  if (fractional > 0) skeleton += std::string(fractional, 'S');
  if (!comp[10].empty()) {
    const std::string& z = comp[10];
    skeleton += z == "short" ? "z" : z == "long" ? "zzzz" : z == "shortOffset" ? "O" : z == "longOffset" ? "OOOO"
                : z == "shortGeneric" ? "v" : "vvvv";
  }
  c.pattern = getBestPattern(skeleton);
  bool hasHour = !comp[6].empty();
  c.hourCycle = hasHour ? hc : "";
  if (hasHour) {
    c.pattern.full = applyHourCycle(c.pattern.full, hc);
    if (!c.pattern.time.empty()) c.pattern.time = applyHourCycle(c.pattern.time, hc);
  }
  return true;
}

// TimeClip (ECMA-262 §21.4.1.31) and the RangeError of FormatDateTime.
bool clipTime(JSContext* ctx, JSValueConst date, double& out) {
  if (JS_IsUndefined(date)) {
    Realm* realm = realmFor(ctx);
    out = std::floor(realm ? realm->runtime().wallClockMs() : 0);
    return true;
  }
  if (JS_ToFloat64(ctx, &out, date) < 0) return false;
  if (!std::isfinite(out) || std::fabs(out) > 8.64e15) {
    JS_ThrowRangeError(ctx, "Invalid time value");
    return false;
  }
  out = std::trunc(out) + 0.0;
  return true;
}

// --- formatRange (§11.5.9-§11.5.11, ICU DateIntervalFormat en data) ----------------------

int fieldLevel(char ch) {
  switch (ch) {
    case 'G': return 0;
    case 'y': case 'Y': return 1;
    case 'M': case 'L': return 2;
    case 'd': case 'E': case 'c': case 'e': return 3;
    case 'a': case 'B': return 4;
    case 'h': case 'H': case 'K': case 'k': return 5;
    case 'm': return 6;
    case 's': return 7;
    case 'S': return 8;
  }
  return -1;  // time zone names and literals
}

// The greatest calendar field (level as above) in which x and y differ; 9 when equal.
int greatestDifference(const LocalTime& a, const LocalTime& b, bool twelveHour) {
  if ((a.year > 0) != (b.year > 0)) return 0;
  if (a.year != b.year) return 1;
  if (a.month != b.month) return 2;
  if (a.day != b.day) return 3;
  if (twelveHour && (a.hour < 12) != (b.hour < 12)) return 4;
  if (a.hour != b.hour) return 5;
  if (a.minute != b.minute) return 6;
  if (a.second != b.second) return 7;
  if (a.millisecond != b.millisecond) return 8;
  return 9;
}

void setSource(Parts& parts, const char* source) {
  for (Part& p : parts) p.source = source;
}

const char* const kRangeSeparator = " \xE2\x80\x93 ";

Parts fullRepeat(const DateTimeConfig& c, const std::string& pattern, double x, double y) {
  Parts a = formatPattern(c, pattern, x), b = formatPattern(c, pattern, y);
  setSource(a, "startRange");
  setSource(b, "endRange");
  a.push_back({"literal", kRangeSeparator, "shared", ""});
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

// An en interval pattern built from `pattern` (CLDR en intervalFormats such
// as "MMM d – d, y" and "h:mm – h:mm a"): the date fields and day periods
// more significant than the greatest difference `level` (equal in both
// dates) and time zone names are shared before or after the range.
Parts intervalFormat(const DateTimeConfig& c, const std::string& pattern, int level, double x, double y) {
  std::vector<Token> tokens = tokenize(pattern);
  int n = static_cast<int>(tokens.size());
  int first = -1, last = -1;
  for (int i = 0; i < n; ++i) {
    const Token& t = tokens[i];
    if (t.literal) continue;
    int l = fieldLevel(t.text[0]);
    bool weekday = t.text[0] == 'E' || t.text[0] == 'c' || t.text[0] == 'e';
    // Hours, minutes and seconds always repeat ("h:mm – h:mm a").
    if (l >= 0 && (weekday || l >= level || l >= 5)) {
      if (first < 0) first = i;
      last = i;
    }
  }
  auto slice = [&](int from, int to) {
    return untokenize(std::vector<Token>(tokens.begin() + from, tokens.begin() + to));
  };
  if (first < 0) {
    Parts single = formatPattern(c, pattern, x);
    setSource(single, "shared");
    return single;
  }
  Parts out = formatPattern(c, slice(0, first), x);
  setSource(out, "shared");
  Parts a = formatPattern(c, slice(first, last + 1), x);
  setSource(a, "startRange");
  out.insert(out.end(), a.begin(), a.end());
  out.push_back({"literal", kRangeSeparator, "shared", ""});
  Parts b = formatPattern(c, slice(first, last + 1), y);
  setSource(b, "endRange");
  out.insert(out.end(), b.begin(), b.end());
  Parts suffix = formatPattern(c, slice(last + 1, n), y);
  setSource(suffix, "shared");
  out.insert(out.end(), suffix.begin(), suffix.end());
  return out;
}

bool hasField(const std::string& pattern, std::string_view chars, size_t maxLen) {
  for (const Token& t : tokenize(pattern))
    if (!t.literal && chars.find(t.text[0]) != std::string_view::npos && t.text.size() <= maxLen) return true;
  return false;
}

// Interval formatting of a date-only or time-only pattern: CLDR en has no
// interval patterns for numeric months, seconds, or a changing AM/PM, which
// fall back to "{0} – {1}".
Parts formatIntervalPart(const DateTimeConfig& c, const std::string& pattern, int level, double x, double y) {
  bool fallback = level >= 4 ? (level == 4 || hasField(pattern, "sS", 99)) : hasField(pattern, "ML", 2);
  return fallback ? fullRepeat(c, pattern, x, y) : intervalFormat(c, pattern, level, x, y);
}

Parts formatRangeParts(const DateTimeConfig& c, double x, double y) {
  const std::string& full = c.pattern.full;
  bool twelveHour = false, hasDate = false, hasTime = false;
  int finest = -1;
  for (const Token& t : tokenize(full)) {
    if (t.literal) continue;
    int l = fieldLevel(t.text[0]);
    if (t.text[0] == 'a' || t.text[0] == 'h' || t.text[0] == 'K') twelveHour = true;
    if (l >= 0 && l <= 3) hasDate = true;
    if (l >= 4) hasTime = true;
    finest = std::max(finest, l);
  }
  LocalTime a = toLocal(x, c.timeZone), b = toLocal(y, c.timeZone);
  int level = greatestDifference(a, b, twelveHour);
  if (level == 4 && !twelveHour) level = 5;
  if (level > finest) {
    Parts single = formatPattern(c, full, x);
    setSource(single, "shared");
    return single;
  }
  if (!hasDate && level <= 3) {
    // A time-only format across days shows the dates too (ICU adds "yMd").
    std::string withDate = applyGlue("{1}, {0}", getBestPattern("yMd").full, full);
    return fullRepeat(c, withDate, x, y);
  }
  if (hasDate && hasTime) {
    if (level <= 3 || c.pattern.date.empty()) return fullRepeat(c, full, x, y);
    // Same day: the date is shared and the time forms the interval, joined
    // by the medium glue whatever the style (ICU DateIntervalFormat).
    std::string glue = "{1}, {0}";
    size_t zero = glue.find("{0}");
    std::string before = applyGlue(glue.substr(0, zero), c.pattern.date, "");
    Parts out = formatPattern(c, before, x);
    setSource(out, "shared");
    Parts time = formatIntervalPart(c, c.pattern.time, level, x, y);
    out.insert(out.end(), time.begin(), time.end());
    return out;
  }
  return formatIntervalPart(c, full, level, x, y);
}

// --- the JS class -----------------------------------------------------------------------------

DateTimeFormatData* thisDateTimeFormat(JSContext* ctx, JSValueConst v, const char* method) {
  return unwrap<DateTimeFormatData>(ctx, v, Kind::DateTimeFormat, method);
}

JSValue dateTimeFormatConstructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  auto* data = new DateTimeFormatData();
  if (!createDateTimeFormat(ctx, data->config, argc > 0 ? argv[0] : JS_UNDEFINED, argc > 1 ? argv[1] : JS_UNDEFINED,
                            "any", "date")) {
    delete data;
    return JS_EXCEPTION;
  }
  return newInstance(ctx, newTarget, Kind::DateTimeFormat, data);
}

JSValue partsToString(JSContext* ctx, const Parts& parts) {
  std::string s = joinParts(parts);
  return JS_NewStringLen(ctx, s.data(), s.size());
}

JSValue boundDateFormat(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int, JSValueConst* data) {
  DateTimeFormatData* dtf = thisDateTimeFormat(ctx, data[0], "format");
  if (!dtf) return JS_EXCEPTION;
  double t;
  if (!clipTime(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, t)) return JS_EXCEPTION;
  return partsToString(ctx, formatPattern(dtf->config, dtf->config.pattern.full, t));
}

JSValue dateTimeFormatFormatGetter(JSContext* ctx, JSValueConst thisVal) {
  DateTimeFormatData* dtf = thisDateTimeFormat(ctx, thisVal, "format");
  if (!dtf) return JS_EXCEPTION;
  if (JS_IsUndefined(dtf->cached)) dtf->cached = JS_NewCFunctionData(ctx, boundDateFormat, 1, 0, 1, &thisVal);
  return JS_DupValue(ctx, dtf->cached);
}

JSValue dateTimeFormatToParts(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  DateTimeFormatData* dtf = thisDateTimeFormat(ctx, thisVal, "formatToParts");
  if (!dtf) return JS_EXCEPTION;
  double t;
  if (!clipTime(ctx, argc > 0 ? argv[0] : JS_UNDEFINED, t)) return JS_EXCEPTION;
  return partsToArray(ctx, formatPattern(dtf->config, dtf->config.pattern.full, t));
}

JSValue dateTimeFormatRange(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int toParts) {
  DateTimeFormatData* dtf = thisDateTimeFormat(ctx, thisVal, toParts ? "formatRangeToParts" : "formatRange");
  if (!dtf) return JS_EXCEPTION;
  JSValueConst start = argc > 0 ? argv[0] : JS_UNDEFINED;
  JSValueConst end = argc > 1 ? argv[1] : JS_UNDEFINED;
  if (JS_IsUndefined(start) || JS_IsUndefined(end)) return JS_ThrowTypeError(ctx, "startDate or endDate is undefined");
  double x, y;
  if (!clipTime(ctx, start, x) || !clipTime(ctx, end, y)) return JS_EXCEPTION;
  Parts parts = formatRangeParts(dtf->config, x, y);
  return toParts ? partsToArray(ctx, parts) : partsToString(ctx, parts);
}

// Intl.DateTimeFormat.prototype.resolvedOptions (§11.3.7, table 17 order),
// the component widths read back from the pattern.
JSValue dateTimeFormatResolvedOptions(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  DateTimeFormatData* dtf = thisDateTimeFormat(ctx, thisVal, "resolvedOptions");
  if (!dtf) return JS_EXCEPTION;
  const DateTimeConfig& c = dtf->config;
  std::vector<std::pair<const char*, JSValue>> props;
  props.push_back({"locale", JS_NewString(ctx, c.locale.c_str())});
  props.push_back({"calendar", JS_NewString(ctx, c.calendar.c_str())});
  props.push_back({"numberingSystem", JS_NewString(ctx, c.numberingSystem.c_str())});
  props.push_back({"timeZone", JS_NewString(ctx, c.timeZone.c_str())});
  if (!c.hourCycle.empty()) {
    props.push_back({"hourCycle", JS_NewString(ctx, c.hourCycle.c_str())});
    props.push_back({"hour12", JS_NewBool(ctx, c.hourCycle == "h11" || c.hourCycle == "h12")});
  }
  if (c.dateStyle.empty() && c.timeStyle.empty()) {
    std::string values[11];
    for (const Token& t : tokenize(c.pattern.full)) {
      if (t.literal) continue;
      int n = static_cast<int>(t.text.size());
      auto text = [&] { return n == 4 ? "long" : n == 5 ? "narrow" : "short"; };
      auto num = [&] { return n == 2 ? "2-digit" : "numeric"; };
      switch (t.text[0]) {
        case 'E': case 'c': case 'e': values[0] = text(); break;
        case 'G': values[1] = text(); break;
        case 'y': values[2] = num(); break;
        case 'M': case 'L': values[3] = n <= 2 ? num() : text(); break;
        case 'd': values[4] = num(); break;
        case 'B': values[5] = text(); break;
        case 'h': case 'H': case 'K': case 'k': values[6] = num(); break;
        case 'm': values[7] = num(); break;
        case 's': values[8] = num(); break;
        case 'S': values[9] = std::to_string(n); break;
        case 'z': values[10] = n >= 4 ? "long" : "short"; break;
        case 'O': values[10] = n >= 4 ? "longOffset" : "shortOffset"; break;
        case 'v': values[10] = n >= 4 ? "longGeneric" : "shortGeneric"; break;
      }
    }
    for (int i = 0; i < 11; ++i) {
      if (values[i].empty()) continue;
      props.push_back({kComponents[i].name, i == 9 ? JS_NewInt32(ctx, std::stoi(values[i]))
                                                   : JS_NewString(ctx, values[i].c_str())});
    }
  }
  if (!c.dateStyle.empty()) props.push_back({"dateStyle", JS_NewString(ctx, c.dateStyle.c_str())});
  if (!c.timeStyle.empty()) props.push_back({"timeStyle", JS_NewString(ctx, c.timeStyle.c_str())});
  return makeObject(ctx, std::move(props));
}

const JSCFunctionListEntry kDateTimeFormatProto[] = {
    JS_CGETSET_DEF("format", dateTimeFormatFormatGetter, nullptr),
    JS_CFUNC_DEF("formatToParts", 1, dateTimeFormatToParts),
    JS_CFUNC_MAGIC_DEF("formatRange", 2, dateTimeFormatRange, 0),
    JS_CFUNC_MAGIC_DEF("formatRangeToParts", 2, dateTimeFormatRange, 1),
    JS_CFUNC_DEF("resolvedOptions", 0, dateTimeFormatResolvedOptions),
};

}  // namespace

void installDateTimeFormat(JSContext* ctx, JSValueConst intl) {
  installConstructor(ctx, intl,
                     {Kind::DateTimeFormat, "DateTimeFormat", dateTimeFormatConstructor, 0, kDateTimeFormatProto,
                      static_cast<int>(sizeof(kDateTimeFormatProto) / sizeof(kDateTimeFormatProto[0])), true});
}

// Date.prototype.toLocaleString / toLocaleDateString / toLocaleTimeString
// (§19.4.1-§19.4.3): "Invalid Date" for NaN, else a fresh DateTimeFormat.
JSValue dateToLocaleString(JSContext* ctx, double t, JSValueConst locales, JSValueConst options, const char* required,
                           const char* defaults) {
  if (std::isnan(t)) return JS_NewString(ctx, "Invalid Date");
  DateTimeConfig c;
  if (!createDateTimeFormat(ctx, c, locales, options, required, defaults)) return JS_EXCEPTION;
  return partsToString(ctx, formatPattern(c, c.pattern.full, t));
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
