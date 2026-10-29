#include "html/forms/input_types.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "base/string_utils.h"
#include "css/values/color_parser.h"
#include "gfx/color.h"
#include "gfx/color_space.h"
#include "html/forms/form_support.h"

namespace web::html::forms {
namespace {

constexpr const char* kTypeNames[] = {"hidden", "text", "search", "tel", "url", "email", "password", "date", "month", "week", "time",
                                      "datetime-local", "number", "range", "color", "checkbox", "radio", "file", "submit", "image",
                                      "reset", "button"};
constexpr double kDayMs = 86400000.0, kWeekMs = 7 * kDayMs;
constexpr double kMaxTimeMs = 8.64e15;  // the largest time value of a JavaScript Date; 275760-09-13

// Howard Hinnant's days_from_civil / civil_from_days: proleptic Gregorian, day 0 = 1970-01-01.
int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}
void civilFromDays(int64_t z, int64_t& y, unsigned& m, unsigned& d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = static_cast<int64_t>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp < 10 ? mp + 3 : mp - 9;
  y += m <= 2;
}
bool isLeapYear(int64_t y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
int daysInMonth(int64_t y, int m) {
  static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && isLeapYear(y) ? 29 : d[m - 1];
}
// ISO weekday of a day number, Monday = 1 .. Sunday = 7 (1970-01-01 was a Thursday).
int isoWeekday(int64_t days) { return static_cast<int>(((days % 7) + 7 + 3) % 7) + 1; }
int weeksInYear(int64_t y) {  // HTML §2.3.5.8: 53 weeks when Jan 1 is a Thursday, or a Wednesday in a leap year
  int64_t jan1 = daysFromCivil(y, 1, 1);
  int wd = isoWeekday(jan1);
  return wd == 4 || (wd == 3 && isLeapYear(y)) ? 53 : 52;
}
int64_t mondayOfWeek1(int64_t y) {
  int64_t jan4 = daysFromCivil(y, 1, 4);
  return jan4 - (isoWeekday(jan4) - 1);
}

struct Cursor {
  StringView s;
  size_t i = 0;
  bool atEnd() const { return i >= s.size(); }
  bool eat(char16_t c) {
    if (i < s.size() && s[i] == c) return ++i, true;
    return false;
  }
  // Collects between min and max ASCII digits (max 0 = unbounded); false when fewer than min.
  bool digits(size_t min, size_t max, int64_t& out) {
    size_t start = i;
    int64_t v = 0;
    while (i < s.size() && isASCIIDigit(s[i]) && (max == 0 || i - start < max)) {
      if (v > INT64_MAX / 20) return false;
      v = v * 10 + (s[i++] - '0');
    }
    out = v;
    return i - start >= min;
  }
};

bool yearInRange(int64_t y) { return y >= 1 && y <= 275760; }

bool parseYearMonth(Cursor& c, int64_t& y, int& m) {
  int64_t mm;
  if (!c.digits(4, 0, y) || !yearInRange(y) || !c.eat('-') || !c.digits(2, 2, mm) || mm < 1 || mm > 12) return false;
  m = static_cast<int>(mm);
  return true;
}
bool parseDateParts(Cursor& c, int64_t& y, int& m, int& d) {
  int64_t dd;
  if (!parseYearMonth(c, y, m) || !c.eat('-') || !c.digits(2, 2, dd) || dd < 1 || dd > daysInMonth(y, m)) return false;
  d = static_cast<int>(dd);
  return true;
}
// "HH:MM[:SS[.f{1,3}]]" -> milliseconds since midnight.
bool parseTimeParts(Cursor& c, int& ms) {
  int64_t h, mi, sec = 0, frac = 0;
  if (!c.digits(2, 2, h) || h > 23 || !c.eat(':') || !c.digits(2, 2, mi) || mi > 59) return false;
  if (c.eat(':')) {
    if (!c.digits(2, 2, sec) || sec > 59) return false;
    if (c.eat('.')) {
      size_t start = c.i;
      int64_t f;
      if (!c.digits(1, 3, f)) return false;
      size_t n = c.i - start;
      for (size_t k = n; k < 3; ++k) f *= 10;
      frac = f;
    }
  }
  ms = static_cast<int>(((h * 60 + mi) * 60 + sec) * 1000 + frac);
  return true;
}
std::optional<double> weekToMs(int64_t y, int w) {
  if (!yearInRange(y) || w < 1 || w > weeksInYear(y)) return std::nullopt;
  double ms = static_cast<double>(mondayOfWeek1(y) + (w - 1) * 7) * kDayMs;
  if (ms > kMaxTimeMs) return std::nullopt;
  return ms;
}

String pad(int64_t v, size_t width) {
  std::string s = std::to_string(v);
  while (s.size() < width) s.insert(s.begin(), '0');
  return String(s.c_str());
}
String formatTimeOfDay(int ms) {
  int h = ms / 3600000, m = ms / 60000 % 60, s = ms / 1000 % 60, f = ms % 1000;
  String out = pad(h, 2) + StringView(u":") + pad(m, 2);
  if (s || f) {
    out = out + StringView(u":") + pad(s, 2);
    if (f) {
      std::string frac = std::to_string(f);
      while (frac.size() < 3) frac.insert(frac.begin(), '0');
      while (frac.back() == '0') frac.pop_back();
      out = out + StringView(u".") + String(frac.c_str());
    }
  }
  return out;
}
String formatDate(int64_t days) {
  int64_t y;
  unsigned m, d;
  civilFromDays(days, y, m, d);
  return pad(y, 4) + StringView(u"-") + pad(m, 2) + StringView(u"-") + pad(d, 2);
}

// Rounds to 15 significant digits so decimal step arithmetic (0.1 * 3) prints like Chrome's Decimal results.
double tidy(double v) {
  if (!std::isfinite(v) || v == 0) return v;
  char buf[40];
  std::snprintf(buf, sizeof buf, "%.15g", v);
  return std::strtod(buf, nullptr);
}

bool inTypeSet(InputType t, std::initializer_list<InputType> set) {
  for (InputType x : set)
    if (x == t) return true;
  return false;
}

}  // namespace

InputType inputTypeFromAttribute(const String& v) {
  for (size_t i = 0; i < std::size(kTypeNames); ++i)
    if (v.equalsIgnoringASCIICase(String(kTypeNames[i]).view())) return static_cast<InputType>(i);
  return InputType::Text;
}
const char* inputTypeName(InputType t) { return kTypeNames[static_cast<size_t>(t)]; }

ValueMode valueModeOf(InputType t) {
  switch (t) {
    case InputType::Hidden: case InputType::Submit: case InputType::Image: case InputType::Reset: case InputType::Button: return ValueMode::Default;
    case InputType::Checkbox: case InputType::Radio: return ValueMode::DefaultOn;
    case InputType::File: return ValueMode::Filename;
    default: return ValueMode::Value;
  }
}
bool isDateTimeType(InputType t) { return inTypeSet(t, {InputType::Date, InputType::Month, InputType::Week, InputType::Time, InputType::DatetimeLocal}); }
bool hasStepRange(InputType t) { return isDateTimeType(t) || t == InputType::Number || t == InputType::Range; }
bool isTextInputType(InputType t) { return inTypeSet(t, {InputType::Text, InputType::Search, InputType::Tel, InputType::Url, InputType::Email, InputType::Password}); }
bool selectionApplies(InputType t) { return inTypeSet(t, {InputType::Text, InputType::Search, InputType::Tel, InputType::Url, InputType::Password}); }
bool requiredApplies(InputType t) {
  return isTextInputType(t) || isDateTimeType(t) || inTypeSet(t, {InputType::Number, InputType::Checkbox, InputType::Radio, InputType::File});
}
bool readonlyApplies(InputType t) { return isTextInputType(t) || isDateTimeType(t) || t == InputType::Number; }
bool placeholderApplies(InputType t) { return isTextInputType(t) || t == InputType::Number; }
bool isButtonType(InputType t) { return inTypeSet(t, {InputType::Submit, InputType::Image, InputType::Reset, InputType::Button}); }
bool isSubmitButtonType(InputType t) { return t == InputType::Submit || t == InputType::Image; }

std::optional<double> stringToNumber(InputType t, const String& s) {
  Cursor c{s.view()};
  int64_t y;
  int m, d, ms;
  switch (t) {
    case InputType::Number: case InputType::Range: return parseValidFloat(s);
    case InputType::Date: {
      if (!parseDateParts(c, y, m, d) || !c.atEnd()) return std::nullopt;
      double v = static_cast<double>(daysFromCivil(y, m, d)) * kDayMs;
      return v > kMaxTimeMs ? std::nullopt : std::optional<double>(v);
    }
    case InputType::Month: {
      if (!parseYearMonth(c, y, m) || !c.atEnd() || (y == 275760 && m > 9)) return std::nullopt;
      return static_cast<double>((y - 1970) * 12 + (m - 1));
    }
    case InputType::Week: {
      int64_t w;
      if (!c.digits(4, 0, y) || !c.eat('-') || !c.eat('W') || !c.digits(2, 2, w) || !c.atEnd()) return std::nullopt;
      return weekToMs(y, static_cast<int>(w));
    }
    case InputType::Time: {
      if (!parseTimeParts(c, ms) || !c.atEnd()) return std::nullopt;
      return static_cast<double>(ms);
    }
    case InputType::DatetimeLocal: {
      if (!parseDateParts(c, y, m, d) || !(c.eat('T') || c.eat(' ')) || !parseTimeParts(c, ms) || !c.atEnd()) return std::nullopt;
      double v = static_cast<double>(daysFromCivil(y, m, d)) * kDayMs + ms;
      return v > kMaxTimeMs ? std::nullopt : std::optional<double>(v);
    }
    default: return std::nullopt;
  }
}

std::optional<String> numberToString(InputType t, double v) {
  if (!std::isfinite(v)) return std::nullopt;
  int64_t y;
  unsigned m, d;
  switch (t) {
    case InputType::Number: case InputType::Range: return floatToString(v);
    case InputType::Date: case InputType::DatetimeLocal: {
      if (std::fabs(v) > kMaxTimeMs) return std::nullopt;
      double days = std::floor(v / kDayMs);
      civilFromDays(static_cast<int64_t>(days), y, m, d);
      if (!yearInRange(y)) return std::nullopt;
      String date = formatDate(static_cast<int64_t>(days));
      if (t == InputType::Date) return date;
      return date + StringView(u"T") + formatTimeOfDay(static_cast<int>(std::floor(v - days * kDayMs)));
    }
    case InputType::Month: {
      double months = std::round(v);  // Chrome rounds fractional months
      y = 1970 + static_cast<int64_t>(std::floor(months / 12));
      int mo = static_cast<int>(months - std::floor(months / 12) * 12) + 1;
      if (!yearInRange(y) || (y == 275760 && mo > 9)) return std::nullopt;
      return pad(y, 4) + StringView(u"-") + pad(mo, 2);
    }
    case InputType::Week: {
      if (std::fabs(v) > kMaxTimeMs) return std::nullopt;
      int64_t days = static_cast<int64_t>(std::floor(v / kDayMs));
      int64_t thursday = days - (isoWeekday(days) - 1) + 3;  // the Thursday decides the week-year
      civilFromDays(thursday, y, m, d);
      if (!yearInRange(y)) return std::nullopt;
      int64_t week = (thursday - daysFromCivil(y, 1, 1)) / 7 + 1;
      return pad(y, 4) + StringView(u"-W") + pad(week, 2);
    }
    case InputType::Time: {
      double ms = std::fmod(std::floor(v), kDayMs);
      if (ms < 0) ms += kDayMs;
      return formatTimeOfDay(static_cast<int>(ms));
    }
    default: return std::nullopt;
  }
}

bool isValidSimpleColor(const String& s) {
  StringView v = s.view();
  if (v.size() != 7 || v[0] != '#') return false;
  for (size_t i = 1; i < 7; ++i)
    if (!isASCIIHexDigit(v[i])) return false;
  return true;
}

bool isValidEmailAddress(const String& s) {
  // HTML §4.10.5.1.5 "valid e-mail address": atext+ @ label(.label)*, labels of 1-63 letter-digit-hyphen characters.
  StringView v = s.view();
  size_t at = v.find(u'@');
  if (at == StringView::npos || at == 0 || v.find(u'@', at + 1) != StringView::npos) return false;
  for (size_t i = 0; i < at; ++i) {
    char16_t c = v[i];
    if (!isASCIIAlphanumeric(c) && StringView(u".!#$%&'*+/=?^_`{|}~-").find(c) == StringView::npos) return false;
  }
  StringView domain = v.substr(at + 1);
  if (domain.empty()) return false;
  size_t start = 0;
  while (true) {
    size_t dot = domain.find(u'.', start);
    StringView label = domain.substr(start, dot == StringView::npos ? StringView::npos : dot - start);
    if (label.empty() || label.size() > 63 || label.front() == '-' || label.back() == '-') return false;
    for (char16_t c : label)
      if (!isASCIIAlphanumeric(c) && c != '-') return false;
    if (dot == StringView::npos) break;
    start = dot + 1;
  }
  return true;
}

StepRange stepRangeFor(InputType t, const RangeAttributes& a) {
  StepRange r;
  switch (t) {
    case InputType::Date: r.scale = kDayMs; break;
    case InputType::Week: r.scale = kWeekMs; r.base = -259200000.0; break;  // §4.10.5.1.x: the Monday of 1970-W01
    case InputType::Time: r.scale = 1000, r.defaultStep = 60; break;
    case InputType::DatetimeLocal: r.scale = 1000, r.defaultStep = 60; break;
    default: break;  // number, range, month: scale 1, default step 1
  }
  auto num = [&](const String& s) { return s.isNull() ? std::nullopt : stringToNumber(t, s); };
  if (auto v = num(a.min)) r.hasMin = true, r.min = *v;
  if (auto v = num(a.max)) r.hasMax = true, r.max = *v;
  if (t == InputType::Range) {  // §4.10.5.1.13: default minimum 0, maximum 100; maximum never below minimum
    if (!r.hasMin) r.hasMin = true, r.min = 0;
    if (!r.hasMax) r.hasMax = true, r.max = 100;
    if (r.max < r.min) r.max = r.min;
  }
  double stepValue = r.defaultStep;
  if (!a.step.isNull()) {
    if (a.step.equalsIgnoringASCIICase(u"any")) r.hasStep = false;
    else if (auto s = parseValidFloat(a.step); s && *s > 0) stepValue = *s;
  }
  r.step = stepValue * r.scale;
  switch (t) {  // the limits stepping stays inside (Blink's per-type default minimum and maximum)
    case InputType::Date: r.stepMin = -62135596800000.0, r.stepMax = kMaxTimeMs; break;
    case InputType::DatetimeLocal: r.stepMin = -62135596800000.0, r.stepMax = kMaxTimeMs + kDayMs - 1; break;
    case InputType::Month: r.stepMin = -23628, r.stepMax = (275760 - 1970) * 12 + 8; break;
    case InputType::Week: r.stepMin = -62135596800000.0, r.stepMax = *stringToNumber(InputType::Week, "275760-W37"); break;
    case InputType::Time: r.stepMin = 0, r.stepMax = kDayMs - 1; break;
    default: break;
  }
  if (r.hasMin) r.base = r.min;
  else if (auto v = num(a.valueAttribute)) r.base = *v;
  return r;
}

bool stepMatches(const StepRange& r, double v) {
  if (!r.hasStep || r.step <= 0) return true;
  double q = (v - r.base) / r.step;
  return std::fabs(q - std::nearbyint(q)) <= std::max(1e-9, std::fabs(q) * 4e-15);
}

namespace {
double stepFloor(const StepRange& r, double v) {
  double q = (v - r.base) / r.step;
  double n = std::fabs(q - std::nearbyint(q)) <= std::max(1e-9, std::fabs(q) * 4e-15) ? std::nearbyint(q) : std::floor(q);
  return tidy(r.base + n * r.step);
}
double stepCeil(const StepRange& r, double v) {
  double q = (v - r.base) / r.step;
  double n = std::fabs(q - std::nearbyint(q)) <= std::max(1e-9, std::fabs(q) * 4e-15) ? std::nearbyint(q) : std::ceil(q);
  return tidy(r.base + n * r.step);
}
}  // namespace

double nearestValidValue(const StepRange& r, double v) {
  double out = v;
  if (r.hasStep && r.step > 0) {
    double lo = stepFloor(r, v), hi = stepCeil(r, v);
    out = (v - lo) < (hi - v) ? lo : hi;  // ties go to the larger value
    if (r.hasMin && out < r.min) out = stepCeil(r, r.min);
    if (r.hasMax && out > r.max) out = stepFloor(r, r.max);
  }
  if (r.hasMin && out < r.min) out = r.min;
  if (r.hasMax && out > r.max) out = r.max;
  return tidy(out);
}

double rangeDefaultValue(const StepRange& r) { return r.max < r.min ? r.min : r.min + (r.max - r.min) / 2; }

std::optional<double> stepValue(InputType t, const RangeAttributes& attrs, double current, int n, bool& error) {
  error = false;
  StepRange r = stepRangeFor(t, attrs);
  if (!r.hasStep) return error = true, std::nullopt;
  if (r.reversed()) return std::nullopt;
  double lo = r.hasMin ? r.min : r.stepMin, hi = r.hasMax ? r.max : r.stepMax;
  // An empty value steps from 0, but moving to the limit that value lies beyond is not "the wrong direction" (Blink).
  bool empty = std::isnan(current);
  double value = empty ? 0 : current;
  double reference = empty ? std::min(std::max(0.0, lo), hi) : value;
  int count = n < 0 ? -n : n, dir = n < 0 ? -1 : 1;
  if (!stepMatches(r, value)) {
    value = dir < 0 ? stepFloor(r, value) : stepCeil(r, value);
    if (count > 0) --count;  // the snap onto the grid is the first step
  }
  value = tidy(value + dir * static_cast<double>(count) * r.step);
  if (value < lo) value = stepCeil(r, lo);
  if (value > hi) value = stepFloor(r, hi);
  // HTML step 10, as Blink applies it: stepping that moved outward past a limit changes nothing.
  if (count > 0 && ((dir < 0 && value > reference) || (dir > 0 && value < reference))) return std::nullopt;
  return value;
}

std::optional<String> stepToString(InputType t, const StepRange& r, double v) {
  auto s = numberToString(t, v);
  if (!s || (t != InputType::Time && t != InputType::DatetimeLocal)) return s;
  // Blink SerializeWithComponents: the step decides how much of the time shows.
  double step = r.step;
  int64_t whole = static_cast<int64_t>(std::llround(v));
  double dayMs = std::fmod(std::fmod(static_cast<double>(whole), kDayMs) + kDayMs, kDayMs);
  int hour = static_cast<int>(dayMs / 3600000), minute = static_cast<int>(dayMs / 60000) % 60, second = static_cast<int>(dayMs / 1000) % 60, ms = static_cast<int>(dayMs) % 1000;
  String time = pad(hour, 2) + StringView(u":") + pad(minute, 2);
  if (std::fmod(step, 60000.0) != 0) {
    time = time + StringView(u":") + pad(second, 2);
    if (std::fmod(step, 1000.0) != 0) time = time + StringView(u".") + pad(ms, 3);
  }
  if (t == InputType::Time) return time;
  return s->substring(0, s->find('T') + 1) + time.view();
}

namespace {
// Blink ColorInputType::SanitizeValue (Chrome parity, a deliberate widening of HTML's "valid simple color"): any CSS <color>
// written without surrounding whitespace resolves to its opaque sRGB channels; everything else is black.
String sanitizeColor(const String& value) {
  StringView v = value.view();
  if (v.empty() || isASCIIWhitespace(v.front()) || isASCIIWhitespace(v.back())) return "#000000";
  RefPtr<const css::CSSColorValue> parsed = css::parseColorText(v);
  if (!parsed) return "#000000";
  const css::CSSColor& c = parsed->color();
  if (c.form != css::CSSColor::Form::Absolute && c.form != css::CSSColor::Form::System) return "#000000";
  gfx::Color rgb;
  if (c.form == css::CSSColor::Form::Absolute) {  // Chrome clips colors outside sRGB instead of gamut-mapping them
    gfx::Vec3 v{c.noneMask & 1 ? 0 : c.components[0], c.noneMask & 2 ? 0 : c.components[1], c.noneMask & 4 ? 0 : c.components[2]};
    gfx::Vec3 s = gfx::convert(v, c.space, gfx::CssColorSpace::Srgb);
    rgb = gfx::Color(static_cast<float>(s[0]), static_cast<float>(s[1]), static_cast<float>(s[2]));
  } else {
    rgb = css::resolveColor(c, css::ColorResolveContext{});
  }
  auto channel = [](float x) { return static_cast<int>(std::lround(std::min(1.0f, std::max(0.0f, x)) * 255)); };
  static const char hex[] = "0123456789abcdef";
  std::string out = "#";
  for (int ch : {channel(rgb.r), channel(rgb.g), channel(rgb.b)}) {
    out.push_back(hex[ch >> 4]);
    out.push_back(hex[ch & 15]);
  }
  return String(out.c_str());
}
}  // namespace

String formatForMessage(InputType t, double number) {
  if (t == InputType::Number || t == InputType::Range) return floatToString(number);
  auto text = numberToString(t, number);
  if (!text) return floatToString(number);
  DateTimeFields f = splitDateTimeValue(t, *text);
  static const char* const months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
  auto date = [&] { return pad(f.month, 2) + StringView(u"/") + pad(f.day, 2) + StringView(u"/") + String(std::to_string(f.year).c_str()); };
  auto time = [&] {
    String out = String(std::to_string(f.hour % 12 == 0 ? 12 : f.hour % 12).c_str()) + StringView(u":") + pad(f.minute, 2);
    if (f.second || f.millisecond) out = out + StringView(u":") + pad(f.second, 2);
    if (f.millisecond) out = out + StringView(u".") + pad(f.millisecond, 3);
    return out + StringView(f.hour >= 12 ? u" PM" : u" AM");
  };
  switch (t) {
    case InputType::Date: return date();
    case InputType::Month: return String(months[f.month - 1]) + StringView(u" ") + String(std::to_string(f.year).c_str());
    case InputType::Week: return String("Week ") + pad(f.week, 2) + StringView(u", ") + String(std::to_string(f.year).c_str());
    case InputType::Time: return time();
    default: return date() + StringView(u", ") + time();
  }
}

String sanitizeValue(InputType t, const String& value, const RangeAttributes& range) {
  switch (t) {
    case InputType::Text: case InputType::Search: case InputType::Tel: case InputType::Password: return stripNewlines(value);
    case InputType::Url: return stripLeadingAndTrailingWhitespace(stripNewlines(value));
    case InputType::Email: {
      String v = stripNewlines(value);
      if (!range.multiple) return stripLeadingAndTrailingWhitespace(v);
      StringBuilder b;
      bool first = true;
      for (const String& part : v.split(',', true)) {
        if (!first) b.append(u',');
        first = false;
        b.append(stripLeadingAndTrailingWhitespace(part));
      }
      return b.releaseString();
    }
    case InputType::Number: return parseValidFloat(value) ? value : String::emptyString();
    case InputType::Range: {
      StepRange r = stepRangeFor(t, range);
      auto parsed = parseValidFloat(value);
      double v = parsed ? *parsed : rangeDefaultValue(r);
      double fixed = v;
      if (fixed < r.min) fixed = r.min;
      if (fixed > r.max) fixed = r.max;
      if (!stepMatches(r, fixed)) fixed = nearestValidValue(r, fixed);
      return floatToString(fixed);  // Chrome serializes the number canonically (".5" becomes "0.5")
    }
    case InputType::Color: return sanitizeColor(value);
    case InputType::Date: case InputType::Month: case InputType::Week: case InputType::Time:
      return stringToNumber(t, value) ? value : String::emptyString();
    case InputType::DatetimeLocal: {
      auto n = stringToNumber(t, value);
      return n ? *numberToString(t, *n) : String::emptyString();  // the normalized local date and time string
    }
    default: return value;
  }
}

DateTimeFields splitDateTimeValue(InputType t, const String& value) {
  DateTimeFields f;
  auto n = stringToNumber(t, value);
  if (!n) return f;
  f.valid = true;
  int64_t y;
  unsigned m, d;
  if (t == InputType::Month) {
    double months = *n;
    f.year = 1970 + static_cast<int64_t>(std::floor(months / 12));
    f.month = static_cast<int>(months - std::floor(months / 12) * 12) + 1;
    return f;
  }
  if (t == InputType::Week) {
    String s = *numberToString(t, *n);
    f.year = std::atoll(s.substring(0, s.length() - 4).toUtf8().c_str());
    f.week = std::atoi(s.substring(s.length() - 2).toUtf8().c_str());
    return f;
  }
  double days = std::floor(*n / kDayMs);
  double ms = *n - days * kDayMs;
  if (t == InputType::Date || t == InputType::DatetimeLocal) {
    civilFromDays(static_cast<int64_t>(days), y, m, d);
    f.year = y, f.month = static_cast<int>(m), f.day = static_cast<int>(d);
  }
  if (t == InputType::Time || t == InputType::DatetimeLocal) {
    int total = static_cast<int>(ms);
    f.hour = total / 3600000, f.minute = total / 60000 % 60, f.second = total / 1000 % 60, f.millisecond = total % 1000;
  }
  return f;
}

}  // namespace web::html::forms
