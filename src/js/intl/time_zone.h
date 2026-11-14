// Time zones of Intl.DateTimeFormat (ECMA-402 §6.5, §11): IANA names read
// from the system tz database (TZif files with their POSIX TZ footer), UTC,
// fixed offsets ("+05:30") and the machine zone (through localtime_r), plus
// the en display names of the common zones. Internal to src/js/intl.
#pragma once

#if CPP_HTML_ENABLE_JS

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace web::js::intl {

// GetAvailableNamedTimeZoneIdentifier / IsTimeZoneOffsetString +
// CanonicalizeTimeZoneName (§6.5.1-§6.5.2): the case-normalized IANA name
// (UTC aliases become "UTC"), or "+hh:mm" for an offset; nullopt when
// unknown.
std::optional<std::string> canonicalizeTimeZone(std::string_view requested);
// DefaultTimeZone (§6.5.3): the machine zone's IANA name (TZ, else
// /etc/localtime).
std::string defaultTimeZone();

struct ZoneOffset {
  int seconds = 0;  // UTC offset
  bool dst = false;
};
// The offset of `zone` (a canonical name) at epochMs. The default zone uses
// localtime_r, like QuickJS's Date.
ZoneOffset zoneOffsetAt(const std::string& zone, double epochMs);
// True when `zone` observes daylight saving time in the year around epochMs.
bool zoneObservesDst(const std::string& zone, double epochMs);

// The en display name of `zone` at an instant for timeZoneName "short",
// "long", "shortOffset", "longOffset", "shortGeneric" or "longGeneric".
std::string timeZoneDisplayName(const std::string& zone, std::string_view style, double epochMs);

std::vector<std::string> availableTimeZones();
std::vector<std::string> timeZonesForRegion(const std::string& region);

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
