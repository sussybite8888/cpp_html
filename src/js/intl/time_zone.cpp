// Time zones for Intl.DateTimeFormat (ECMA-402 §6.5, §11.5): IANA names
// resolved case-insensitively against the system tz database, TZif v1-v3
// parsing (RFC 8536) including the POSIX TZ footer for instants past the
// last transition (POSIX.1-2017 §8.3 TZ), fixed offsets, the machine zone
// through localtime_r, and the CLDR en (metazone) display names of common
// zones; other zones show GMT offsets. Owner: js-intl.
#if CPP_HTML_ENABLE_JS

#include "js/intl/time_zone.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <mutex>

#include "js/intl/intl_internal.h"

namespace web::js::intl {

namespace {

const char* const kZoneDirs[] = {"/usr/share/zoneinfo", "/var/db/timezone/zoneinfo", "/usr/lib/zoneinfo",
                                 "/usr/share/lib/zoneinfo"};

std::string zoneDir() {
  if (const char* env = std::getenv("TZDIR"); env && *env) return env;
  for (const char* d : kZoneDirs) {
    struct stat st;
    if (stat(d, &st) == 0 && S_ISDIR(st.st_mode)) return d;
  }
  return kZoneDirs[0];
}

// --- civil calendar (proleptic Gregorian; Hinnant's days_from_civil) ----------------------

int64_t daysFromCivil(int64_t y, int m, int d) {
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

int64_t yearOfDays(int64_t z) {
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  int64_t m = mp + (mp < 10 ? 3 : -9);
  return yoe + era * 400 + (m <= 2);
}

int64_t floorDiv(int64_t a, int64_t b) { return a / b - ((a % b != 0) && ((a < 0) != (b < 0))); }

// --- POSIX TZ rules -----------------------------------------------------------------------

struct PosixRule {
  enum class Kind { Julian1, Julian0, MonthWeekDay } kind = Kind::MonthWeekDay;
  int month = 0, week = 0, day = 0;
  int time = 7200;  // seconds after local midnight
};

struct PosixTz {
  int stdOffset = 0;  // seconds east of UTC
  int dstOffset = 0;
  bool hasDst = false;
  PosixRule start, end;
};

bool parseName(const char*& p) {
  if (*p == '<') {
    while (*p && *p != '>') ++p;
    if (*p != '>') return false;
    ++p;
    return true;
  }
  const char* s = p;
  while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) ++p;
  return p - s >= 3;
}

// [+-]hh[:mm[:ss]] as seconds; POSIX offsets count west, so callers negate.
bool parseHms(const char*& p, int& out, int maxHours) {
  int sign = 1;
  if (*p == '+' || *p == '-') sign = *p++ == '-' ? -1 : 1;
  if (*p < '0' || *p > '9') return false;
  int h = 0;
  while (*p >= '0' && *p <= '9') h = std::min(h * 10 + (*p++ - '0'), 999);
  if (h > maxHours) return false;
  int m = 0, s = 0;
  if (*p == ':') {
    ++p;
    while (*p >= '0' && *p <= '9') m = std::min(m * 10 + (*p++ - '0'), 99);
    if (*p == ':') {
      ++p;
      while (*p >= '0' && *p <= '9') s = std::min(s * 10 + (*p++ - '0'), 99);
    }
  }
  out = sign * (h * 3600 + m * 60 + s);
  return true;
}

bool parseRule(const char*& p, PosixRule& r) {
  auto number = [&](int& v) {
    if (*p < '0' || *p > '9') return false;
    v = 0;
    while (*p >= '0' && *p <= '9') v = std::min(v * 10 + (*p++ - '0'), 9999);
    return true;
  };
  if (*p == 'M') {
    ++p;
    r.kind = PosixRule::Kind::MonthWeekDay;
    if (!number(r.month) || *p++ != '.' || !number(r.week) || *p++ != '.' || !number(r.day)) return false;
    if (r.month < 1 || r.month > 12 || r.week < 1 || r.week > 5 || r.day > 6) return false;
  } else if (*p == 'J') {
    ++p;
    r.kind = PosixRule::Kind::Julian1;
    if (!number(r.day) || r.day < 1 || r.day > 365) return false;
  } else {
    r.kind = PosixRule::Kind::Julian0;
    if (!number(r.day) || r.day > 365) return false;
  }
  if (*p == '/') {
    ++p;
    if (!parseHms(p, r.time, 167)) return false;
  }
  return true;
}

std::optional<PosixTz> parsePosixTz(const std::string& s) {
  const char* p = s.c_str();
  PosixTz tz;
  if (!parseName(p)) return std::nullopt;
  int west;
  if (!parseHms(p, west, 24)) return std::nullopt;
  tz.stdOffset = -west;
  if (!*p) return tz;
  if (!parseName(p)) return std::nullopt;
  tz.hasDst = true;
  tz.dstOffset = tz.stdOffset + 3600;
  if (*p && *p != ',') {
    if (!parseHms(p, west, 24)) return std::nullopt;
    tz.dstOffset = -west;
  }
  if (*p++ != ',' || !parseRule(p, tz.start) || *p++ != ',' || !parseRule(p, tz.end)) return std::nullopt;
  return tz;
}

// The local (wall-clock) seconds since the epoch at which `rule` fires in `year`.
int64_t ruleLocalSeconds(const PosixRule& r, int64_t year) {
  int64_t days;
  if (r.kind == PosixRule::Kind::MonthWeekDay) {
    int64_t first = daysFromCivil(year, r.month, 1);
    int64_t weekdayOfFirst = ((first % 7) + 7 + 4) % 7;  // 1970-01-01 was a Thursday
    int64_t d = (r.day - weekdayOfFirst + 7) % 7 + 7 * (r.week - 1);
    static const int kMonthDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    int monthDays = kMonthDays[r.month - 1] + (r.month == 2 && leap);
    while (d >= monthDays) d -= 7;
    days = first + d;
  } else if (r.kind == PosixRule::Kind::Julian1) {
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    days = daysFromCivil(year, 1, 1) + r.day - 1 + (leap && r.day >= 60);
  } else {
    days = daysFromCivil(year, 1, 1) + r.day;
  }
  return days * 86400 + r.time;
}

ZoneOffset posixOffsetAt(const PosixTz& tz, int64_t t) {
  if (!tz.hasDst) return {tz.stdOffset, false};
  int64_t year = yearOfDays(floorDiv(t + tz.stdOffset, 86400));
  int64_t start = ruleLocalSeconds(tz.start, year) - tz.stdOffset;
  int64_t end = ruleLocalSeconds(tz.end, year) - tz.dstOffset;
  bool dst = start < end ? (t >= start && t < end) : !(t >= end && t < start);
  return {dst ? tz.dstOffset : tz.stdOffset, dst};
}

// --- TZif (RFC 8536) ----------------------------------------------------------------------

struct Zone {
  std::vector<int64_t> transitions;
  std::vector<uint8_t> transitionTypes;
  std::vector<ZoneOffset> types;
  std::optional<PosixTz> footer;
};

uint32_t be32(const unsigned char* p) {
  return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | p[3];
}

std::optional<Zone> parseTzif(const std::string& data) {
  auto header = [&](size_t at, uint32_t counts[6]) {
    if (at + 44 > data.size() || data.compare(at, 4, "TZif") != 0) return false;
    for (int i = 0; i < 6; ++i) counts[i] = be32(reinterpret_cast<const unsigned char*>(data.data()) + at + 20 + 4 * i);
    return true;
  };
  uint32_t c[6];  // isutcnt, isstdcnt, leapcnt, timecnt, typecnt, charcnt
  if (!header(0, c)) return std::nullopt;
  char version = data[4];
  auto blockSize = [](const uint32_t* n, int timeSize) -> uint64_t {
    return uint64_t{n[3]} * timeSize + n[3] + uint64_t{n[4]} * 6 + n[5] + uint64_t{n[2]} * (timeSize + 4) + n[1] + n[0];
  };
  size_t at = 44;
  int timeSize = 4;
  if (version >= '2') {
    uint64_t skip = blockSize(c, 4);
    if (at + skip > data.size() || !header(at + skip, c)) return std::nullopt;
    at += skip + 44;
    timeSize = 8;
  }
  if (c[4] == 0 || c[4] > 256 || c[3] > 100000 || at + blockSize(c, timeSize) > data.size()) return std::nullopt;
  const auto* p = reinterpret_cast<const unsigned char*>(data.data()) + at;
  Zone z;
  for (uint32_t i = 0; i < c[3]; ++i) {
    int64_t t = timeSize == 8 ? static_cast<int64_t>((uint64_t{be32(p)} << 32) | be32(p + 4))
                              : static_cast<int32_t>(be32(p));
    z.transitions.push_back(t);
    p += timeSize;
  }
  for (uint32_t i = 0; i < c[3]; ++i) {
    uint8_t type = *p++;
    if (type >= c[4]) return std::nullopt;
    z.transitionTypes.push_back(type);
  }
  for (uint32_t i = 0; i < c[4]; ++i) {
    z.types.push_back({static_cast<int32_t>(be32(p)), p[4] != 0});
    p += 6;
  }
  if (timeSize == 8) {
    size_t footerAt = at + blockSize(c, 8);
    size_t open = data.find('\n', footerAt);
    size_t close = open == std::string::npos ? open : data.find('\n', open + 1);
    if (close != std::string::npos) z.footer = parsePosixTz(data.substr(open + 1, close - open - 1));
  }
  return z;
}

ZoneOffset zoneOffset(const Zone& z, int64_t t) {
  if (z.transitions.empty() || t < z.transitions.front()) {
    if (z.transitions.empty() && z.footer) return posixOffsetAt(*z.footer, t);
    for (const ZoneOffset& type : z.types)
      if (!type.dst) return type;
    return z.types.front();
  }
  if (t >= z.transitions.back() && z.footer) return posixOffsetAt(*z.footer, t);
  size_t i = std::upper_bound(z.transitions.begin(), z.transitions.end(), t) - z.transitions.begin() - 1;
  return z.types[z.transitionTypes[i]];
}

std::shared_ptr<const Zone> loadZone(const std::string& name) {
  static std::mutex mutex;
  static auto* cache = new std::map<std::string, std::shared_ptr<const Zone>>();
  std::lock_guard<std::mutex> lock(mutex);
  auto it = cache->find(name);
  if (it != cache->end()) return it->second;
  std::shared_ptr<const Zone> zone;
  std::string path = zoneDir() + "/" + name;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    std::string data;
    char buf[8192];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0 && data.size() < (1u << 20)) data.append(buf, n);
    std::fclose(f);
    if (auto parsed = parseTzif(data)) zone = std::make_shared<const Zone>(std::move(*parsed));
  }
  if (cache->size() < 1024) (*cache)[name] = zone;
  return zone;
}

// Resolves `name` case-insensitively against the tz database directory.
std::optional<std::string> findZoneFile(std::string_view name) {
  if (name.empty() || name.size() > 64 || name.front() == '/' || name.back() == '/') return std::nullopt;
  for (char ch : name)
    if (!isAsciiAlnum(std::string_view(&ch, 1)) && ch != '/' && ch != '_' && ch != '-' && ch != '+') return std::nullopt;
  std::string dir = zoneDir();
  std::string resolved;
  size_t start = 0;
  while (start <= name.size()) {
    size_t slash = name.find('/', start);
    std::string part(name.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start));
    if (part.empty() || part == "." || part == "..") return std::nullopt;
    std::string found;
    if (DIR* d = opendir((dir + "/" + resolved).c_str())) {
      while (struct dirent* e = readdir(d)) {
        if (asciiLower(e->d_name) == asciiLower(part)) {
          found = e->d_name;
          break;
        }
      }
      closedir(d);
    }
    if (found.empty()) return std::nullopt;
    resolved += (resolved.empty() ? "" : "/") + found;
    if (slash == std::string_view::npos) break;
    start = slash + 1;
  }
  if (resolved == "posixrules" || resolved == "localtime" || resolved == "Factory") return std::nullopt;
  if (!loadZone(resolved)) return std::nullopt;
  return resolved;
}

bool isUtcAlias(std::string_view name) {
  static const char* const kAliases[] = {"utc",       "etc/utc", "etc/uct",     "uct",           "etc/universal",
                                         "universal", "etc/zulu", "zulu",       "gmt",           "etc/gmt",
                                         "etc/gmt0",  "etc/gmt+0", "etc/gmt-0", "gmt0",          "gmt+0",
                                         "gmt-0",     "etc/greenwich", "greenwich"};
  std::string lower = asciiLower(name);
  for (const char* a : kAliases)
    if (lower == a) return true;
  return false;
}

// "+hh:mm" / "+hhmm" / "+hh" (ECMA-402 IsTimeZoneOffsetString, minute precision).
std::optional<int> parseOffset(std::string_view s) {
  if (s.size() < 3 || (s[0] != '+' && s[0] != '-')) return std::nullopt;
  std::string digits;
  for (size_t i = 1; i < s.size(); ++i) {
    if (s[i] == ':' && i == 3 && s.size() == 6) continue;
    if (s[i] < '0' || s[i] > '9') return std::nullopt;
    digits.push_back(s[i]);
  }
  if (digits.size() != 2 && digits.size() != 4) return std::nullopt;
  if (s.size() == 5 && s.find(':') != std::string_view::npos) return std::nullopt;
  int h = std::stoi(digits.substr(0, 2));
  int m = digits.size() == 4 ? std::stoi(digits.substr(2)) : 0;
  if (h > 23 || m > 59) return std::nullopt;
  int total = h * 60 + m;
  return s[0] == '-' ? -total : total;
}

std::string formatOffset(int minutes) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "%c%02d:%02d", minutes < 0 ? '-' : '+', std::abs(minutes) / 60, std::abs(minutes) % 60);
  return buf;
}

}  // namespace

std::optional<std::string> canonicalizeTimeZone(std::string_view requested) {
  if (auto minutes = parseOffset(requested)) return formatOffset(*minutes);
  if (isUtcAlias(requested)) return std::string("UTC");
  // Directory scans are cached: pages create formatters in loops.
  static std::mutex mutex;
  static auto* cache = new std::map<std::string, std::optional<std::string>, std::less<>>();
  {
    std::lock_guard<std::mutex> lock(mutex);
    auto it = cache->find(requested);
    if (it != cache->end()) return it->second;
  }
  std::optional<std::string> found = findZoneFile(requested);
  std::lock_guard<std::mutex> lock(mutex);
  if (cache->size() < 4096) (*cache)[std::string(requested)] = found;
  return found;
}

std::string defaultTimeZone() {
  std::string candidate;
  if (const char* tz = std::getenv("TZ"); tz && *tz) {
    candidate = tz[0] == ':' ? tz + 1 : tz;
  } else {
    char buf[1024];
    ssize_t n = readlink("/etc/localtime", buf, sizeof buf - 1);
    if (n > 0) candidate.assign(buf, static_cast<size_t>(n));
  }
  size_t z = candidate.find("zoneinfo/");
  if (z != std::string::npos) candidate = candidate.substr(z + 9);
  if (auto c = canonicalizeTimeZone(candidate)) return *c;
  return "UTC";
}

ZoneOffset zoneOffsetAt(const std::string& zone, double epochMs) {
  if (zone == "UTC") return {};
  if (!zone.empty() && (zone[0] == '+' || zone[0] == '-')) {
    std::optional<int> minutes = parseOffset(zone);
    return {minutes ? *minutes * 60 : 0, false};
  }
  int64_t t = static_cast<int64_t>(std::floor(epochMs / 1000));
  if (zone == defaultTimeZone()) {
    time_t tt = static_cast<time_t>(t);
    struct tm tm;
    if (localtime_r(&tt, &tm)) return {static_cast<int>(tm.tm_gmtoff), tm.tm_isdst > 0};
  }
  if (std::shared_ptr<const Zone> z = loadZone(zone)) return zoneOffset(*z, t);
  return {};
}

bool zoneObservesDst(const std::string& zone, double epochMs) {
  int64_t days = floorDiv(static_cast<int64_t>(std::floor(epochMs / 1000)), 86400);
  int64_t year = yearOfDays(days);
  for (int month : {1, 4, 7, 10}) {
    double ms = static_cast<double>(daysFromCivil(year, month, 15)) * 86400000.0;
    if (zoneOffsetAt(zone, ms).dst) return true;
  }
  return false;
}

// --- display names (CLDR en timeZoneNames, metazones) --------------------------------------

namespace {

// zones: space-separated IANA names, each optionally "=Location" (the
// generic location format "{0} Time"; the default is the city). Short names
// are null where en has none (an offset is shown).
struct MetaZone {
  const char* zones;
  const char* shortStd;
  const char* shortDst;
  const char* longStd;
  const char* longDst;
  const char* shortGeneric;  // null: the location format
  const char* longGeneric;
};

const MetaZone kMetaZones[] = {
    {"America/New_York America/Detroit America/Toronto America/Indiana/Indianapolis America/Indianapolis "
     "America/Kentucky/Louisville America/Nassau America/Montreal US/Eastern EST5EDT",
     "EST", "EDT", "Eastern Standard Time", "Eastern Daylight Time", "ET", "Eastern Time"},
    {"America/Chicago America/Winnipeg America/Mexico_City America/Indiana/Knox America/Menominee US/Central CST6CDT",
     "CST", "CDT", "Central Standard Time", "Central Daylight Time", "CT", "Central Time"},
    {"America/Denver America/Boise America/Edmonton America/Phoenix US/Mountain US/Arizona MST7MDT", "MST", "MDT",
     "Mountain Standard Time", "Mountain Daylight Time", "MT", "Mountain Time"},
    {"America/Los_Angeles America/Vancouver America/Tijuana US/Pacific PST8PDT", "PST", "PDT", "Pacific Standard Time",
     "Pacific Daylight Time", "PT", "Pacific Time"},
    {"America/Anchorage America/Juneau America/Nome America/Sitka America/Yakutat US/Alaska", "AKST", "AKDT",
     "Alaska Standard Time", "Alaska Daylight Time", "AKT", "Alaska Time"},
    {"Pacific/Honolulu US/Hawaii", "HST", "HDT", "Hawaii-Aleutian Standard Time", "Hawaii-Aleutian Daylight Time",
     "HST", "Hawaii-Aleutian Time"},
    {"America/Halifax America/Puerto_Rico Atlantic/Bermuda", "AST", "ADT", "Atlantic Standard Time",
     "Atlantic Daylight Time", "AT", "Atlantic Time"},
    {"Europe/London=United_Kingdom", "GMT", nullptr, "Greenwich Mean Time", "British Summer Time", nullptr, nullptr},
    {"Europe/Dublin=Ireland", "GMT", nullptr, "Greenwich Mean Time", "Irish Standard Time", nullptr, nullptr},
    {"Europe/Berlin=Germany Europe/Paris=France Europe/Rome=Italy Europe/Amsterdam=Netherlands "
     "Europe/Brussels=Belgium Europe/Vienna=Austria Europe/Stockholm=Sweden Europe/Oslo=Norway "
     "Europe/Copenhagen=Denmark Europe/Warsaw=Poland Europe/Prague=Czechia Europe/Zurich=Switzerland "
     "Europe/Budapest=Hungary Europe/Belgrade=Serbia Europe/Luxembourg=Luxembourg Europe/Madrid "
     "Europe/Bratislava=Slovakia Europe/Ljubljana=Slovenia Europe/Zagreb=Croatia Europe/Monaco=Monaco "
     "Europe/Malta=Malta Africa/Tunis=Tunisia Africa/Algiers=Algeria",
     nullptr, nullptr, "Central European Standard Time", "Central European Summer Time", nullptr,
     "Central European Time"},
    {"Europe/Athens=Greece Europe/Helsinki=Finland Europe/Kyiv=Ukraine Europe/Kiev=Ukraine Europe/Bucharest=Romania "
     "Europe/Sofia=Bulgaria Europe/Riga=Latvia Europe/Tallinn=Estonia Europe/Vilnius=Lithuania Africa/Cairo=Egypt",
     nullptr, nullptr, "Eastern European Standard Time", "Eastern European Summer Time", nullptr,
     "Eastern European Time"},
    {"Europe/Lisbon Atlantic/Canary Atlantic/Faroe", nullptr, nullptr, "Western European Standard Time",
     "Western European Summer Time", nullptr, "Western European Time"},
    {"Europe/Moscow", nullptr, nullptr, "Moscow Standard Time", "Moscow Summer Time", nullptr, "Moscow Time"},
    {"Asia/Kolkata=India Asia/Calcutta=India", nullptr, nullptr, "India Standard Time", nullptr, nullptr, nullptr},
    {"Asia/Tokyo=Japan", nullptr, nullptr, "Japan Standard Time", "Japan Daylight Time", nullptr, "Japan Time"},
    {"Asia/Shanghai=China Asia/Chongqing=China", nullptr, nullptr, "China Standard Time", "China Daylight Time",
     nullptr, "China Time"},
    {"Asia/Seoul=South_Korea", nullptr, nullptr, "Korean Standard Time", "Korean Daylight Time", nullptr,
     "Korean Time"},
    {"Asia/Hong_Kong", nullptr, nullptr, "Hong Kong Standard Time", "Hong Kong Summer Time", nullptr,
     "Hong Kong Time"},
    {"Asia/Taipei=Taiwan", nullptr, nullptr, "Taipei Standard Time", "Taipei Daylight Time", nullptr, "Taipei Time"},
    {"Asia/Singapore", nullptr, nullptr, "Singapore Standard Time", nullptr, nullptr, nullptr},
    {"Asia/Dubai=United_Arab_Emirates", nullptr, nullptr, "Gulf Standard Time", nullptr, nullptr, nullptr},
    {"Asia/Jerusalem=Israel", nullptr, nullptr, "Israel Standard Time", "Israel Daylight Time", nullptr, "Israel Time"},
    {"Asia/Karachi=Pakistan", nullptr, nullptr, "Pakistan Standard Time", "Pakistan Summer Time", nullptr,
     "Pakistan Time"},
    {"Asia/Bangkok=Thailand Asia/Ho_Chi_Minh=Vietnam", nullptr, nullptr, "Indochina Time", nullptr, nullptr, nullptr},
    {"Asia/Jakarta", nullptr, nullptr, "Western Indonesia Time", nullptr, nullptr, nullptr},
    {"Asia/Manila=Philippines", nullptr, nullptr, "Philippine Standard Time", "Philippine Summer Time", nullptr,
     "Philippine Time"},
    {"Australia/Sydney Australia/Melbourne Australia/Hobart Australia/Brisbane", nullptr, nullptr,
     "Australian Eastern Standard Time", "Australian Eastern Daylight Time", nullptr, "Australian Eastern Time"},
    {"Australia/Adelaide Australia/Darwin", nullptr, nullptr, "Australian Central Standard Time",
     "Australian Central Daylight Time", nullptr, "Australian Central Time"},
    {"Australia/Perth", nullptr, nullptr, "Australian Western Standard Time", "Australian Western Daylight Time",
     nullptr, "Australian Western Time"},
    {"Pacific/Auckland=New_Zealand", nullptr, nullptr, "New Zealand Standard Time", "New Zealand Daylight Time",
     nullptr, "New Zealand Time"},
    {"America/Sao_Paulo", nullptr, nullptr, "Brasilia Standard Time", "Brasilia Summer Time", nullptr,
     "Brasilia Time"},
    {"America/Argentina/Buenos_Aires America/Buenos_Aires", nullptr, nullptr, "Argentina Standard Time",
     "Argentina Summer Time", nullptr, "Argentina Time"},
    {"Africa/Johannesburg=South_Africa", nullptr, nullptr, "South Africa Standard Time", nullptr, nullptr, nullptr},
    {"Africa/Lagos=Nigeria", nullptr, nullptr, "West Africa Standard Time", "West Africa Summer Time", nullptr,
     "West Africa Time"},
    {"Africa/Nairobi=Kenya", nullptr, nullptr, "East Africa Time", nullptr, nullptr, nullptr},
};

// Finds `zone` in the table; `location` receives its location label.
const MetaZone* findMetaZone(const std::string& zone, std::string& location) {
  for (const MetaZone& m : kMetaZones) {
    std::string_view list = m.zones;
    size_t start = 0;
    while (start < list.size()) {
      size_t space = list.find(' ', start);
      std::string_view entry = list.substr(start, space == std::string_view::npos ? std::string_view::npos : space - start);
      size_t eq = entry.find('=');
      if (entry.substr(0, eq) == zone) {
        location = std::string(eq == std::string_view::npos ? std::string_view() : entry.substr(eq + 1));
        return &m;
      }
      if (space == std::string_view::npos) break;
      start = space + 1;
    }
  }
  return nullptr;
}

std::string offsetName(int seconds, bool longForm) {
  int minutes = seconds / 60;
  int h = std::abs(minutes) / 60, m = std::abs(minutes) % 60;
  char buf[32];
  char sign = minutes < 0 ? '-' : '+';
  if (longForm) std::snprintf(buf, sizeof buf, "GMT%c%02d:%02d", sign, h, m);
  else if (m) std::snprintf(buf, sizeof buf, "GMT%c%d:%02d", sign, h, m);
  else std::snprintf(buf, sizeof buf, "GMT%c%d", sign, h);
  return buf;
}

std::string cityOf(const std::string& zone) {
  size_t slash = zone.rfind('/');
  std::string city = slash == std::string::npos ? zone : zone.substr(slash + 1);
  std::replace(city.begin(), city.end(), '_', ' ');
  return city;
}

}  // namespace

std::string timeZoneDisplayName(const std::string& zone, std::string_view style, double epochMs) {
  ZoneOffset off = zoneOffsetAt(zone, epochMs);
  if (style == "shortOffset") return offsetName(off.seconds, false);
  if (style == "longOffset") return offsetName(off.seconds, true);
  bool generic = style == "shortGeneric" || style == "longGeneric";
  bool isLong = style == "long" || style == "longGeneric";
  if (zone == "UTC") {
    if (generic) return offsetName(0, isLong);
    return isLong ? "Coordinated Universal Time" : "UTC";
  }
  std::string location;
  const MetaZone* m = (zone[0] == '+' || zone[0] == '-') ? nullptr : findMetaZone(zone, location);
  if (!m) {
    if (generic && zone.rfind("Etc/", 0) != 0 && zone[0] != '+' && zone[0] != '-') return cityOf(zone) + " Time";
    return offsetName(off.seconds, isLong);
  }
  if (location.empty()) location = cityOf(zone);
  std::replace(location.begin(), location.end(), '_', ' ');
  if (generic) {
    bool observesDst = zoneObservesDst(zone, epochMs);
    if (!isLong) {
      if (m->shortStd && m->shortGeneric) return observesDst ? m->shortGeneric : m->shortStd;
      return location + " Time";
    }
    if (!observesDst && m->longStd) return m->longStd;
    return m->longGeneric ? m->longGeneric : location + " Time";
  }
  if (isLong) {
    const char* name = off.dst ? m->longDst : m->longStd;
    return name ? name : offsetName(off.seconds, true);
  }
  const char* name = off.dst ? m->shortDst : m->shortStd;
  return name ? name : offsetName(off.seconds, false);
}

std::vector<std::string> availableTimeZones() {
  std::vector<std::string> out{"UTC"};
  std::string path = zoneDir() + "/zone1970.tab";
  FILE* f = std::fopen(path.c_str(), "r");
  if (!f) f = std::fopen((zoneDir() + "/zone.tab").c_str(), "r");
  if (!f) return out;
  char line[512];
  while (std::fgets(line, sizeof line, f)) {
    if (line[0] == '#') continue;
    char* save = nullptr;
    strtok_r(line, "\t\n", &save);
    strtok_r(nullptr, "\t\n", &save);
    if (char* name = strtok_r(nullptr, "\t\n", &save)) out.emplace_back(name);
  }
  std::fclose(f);
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::vector<std::string> timeZonesForRegion(const std::string& region) {
  std::vector<std::string> out;
  FILE* f = std::fopen((zoneDir() + "/zone.tab").c_str(), "r");
  if (!f) return out;
  char line[512];
  while (std::fgets(line, sizeof line, f)) {
    if (line[0] == '#') continue;
    char* save = nullptr;
    char* cc = strtok_r(line, "\t\n", &save);
    strtok_r(nullptr, "\t\n", &save);
    char* name = strtok_r(nullptr, "\t\n", &save);
    if (cc && name && region == cc) out.emplace_back(name);
  }
  std::fclose(f);
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
