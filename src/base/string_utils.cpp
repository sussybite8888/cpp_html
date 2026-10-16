#include "base/string_utils.h"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace web {

bool equalIgnoringASCIICase(StringView a, StringView b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (toASCIILower(a[i]) != toASCIILower(b[i])) return false;
  return true;
}

bool equalIgnoringASCIICase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (toASCIILower(static_cast<uint8_t>(a[i])) != toASCIILower(static_cast<uint8_t>(b[i]))) return false;
  return true;
}

std::string toASCIILowerString(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(toASCIILower(static_cast<uint8_t>(c)));
  return out;
}

std::string toASCIIUpperString(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(toASCIIUpper(static_cast<uint8_t>(c)));
  return out;
}

std::string stripASCIIWhitespace(std::string_view s) {
  size_t b = 0, e = s.size();
  while (b < e && isASCIIWhitespace(static_cast<uint8_t>(s[b]))) ++b;
  while (e > b && isASCIIWhitespace(static_cast<uint8_t>(s[e - 1]))) --e;
  return std::string(s.substr(b, e - b));
}

std::optional<int> parseHTMLInteger(StringView s) {
  size_t i = 0;
  while (i < s.size() && isASCIIWhitespace(s[i])) ++i;
  if (i >= s.size()) return std::nullopt;
  bool negative = false;
  if (s[i] == '-') {
    negative = true;
    ++i;
  } else if (s[i] == '+') {
    ++i;
  }
  if (i >= s.size() || !isASCIIDigit(s[i])) return std::nullopt;
  int64_t value = 0;
  while (i < s.size() && isASCIIDigit(s[i])) {
    value = value * 10 + (s[i] - '0');
    if (value > 2147483648LL) value = 2147483648LL;  // clamp, keep consuming
    ++i;
  }
  if (negative) value = -value;
  if (value < -2147483648LL || value > 2147483647LL) return std::nullopt;
  return static_cast<int>(value);
}

std::optional<unsigned> parseHTMLNonNegativeInteger(StringView s) {
  auto v = parseHTMLInteger(s);
  if (!v || *v < 0) return std::nullopt;
  return static_cast<unsigned>(*v);
}

std::optional<double> parseHTMLFloatingPointNumber(StringView s) {
  size_t i = 0;
  while (i < s.size() && isASCIIWhitespace(s[i])) ++i;
  if (i >= s.size()) return std::nullopt;
  std::string ascii;
  size_t start = i;
  if (s[i] == '-' || s[i] == '+') ++i;
  bool digits = false;
  while (i < s.size() && isASCIIDigit(s[i])) {
    ++i;
    digits = true;
  }
  if (i < s.size() && s[i] == '.') {
    ++i;
    while (i < s.size() && isASCIIDigit(s[i])) {
      ++i;
      digits = true;
    }
  }
  if (!digits) return std::nullopt;
  if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
    size_t j = i + 1;
    if (j < s.size() && (s[j] == '-' || s[j] == '+')) ++j;
    if (j < s.size() && isASCIIDigit(s[j])) {
      while (j < s.size() && isASCIIDigit(s[j])) ++j;
      i = j;
    }
  }
  for (size_t k = start; k < i; ++k) ascii.push_back(static_cast<char>(s[k]));
  if (ascii == "-" || ascii == "+") return std::nullopt;
  auto v = parseDouble(ascii);
  if (!v || !std::isfinite(*v)) return std::nullopt;
  if (*v == 0) return 0.0;  // -0 becomes 0 per spec
  return v;
}

std::optional<HTMLDimension> parseHTMLDimension(StringView s) {
  size_t i = 0;
  while (i < s.size() && isASCIIWhitespace(s[i])) ++i;
  if (i >= s.size() || s[i] == '+') {
    if (i < s.size() && s[i] == '+') ++i;
    if (i >= s.size()) return std::nullopt;
  }
  while (i < s.size() && s[i] == '0') ++i;
  if (i >= s.size()) return std::nullopt;  // all zeros: spec says error? ("0" -> 0 handled below)
  if (!isASCIIDigit(s[i])) {
    // Only zeros then a non-digit: value 0 unless we had no digits at all.
    bool sawZero = i > 0 && s[i - 1] == '0';
    if (!sawZero) return std::nullopt;
    return HTMLDimension{0, s[i] == '%'};
  }
  double value = 0;
  while (i < s.size() && isASCIIDigit(s[i])) value = value * 10 + (s[i++] - '0');
  if (i < s.size() && s[i] == '.') {
    ++i;
    double scale = 0.1;
    if (i < s.size() && isASCIIDigit(s[i])) {
      while (i < s.size() && isASCIIDigit(s[i])) {
        value += (s[i++] - '0') * scale;
        scale /= 10;
      }
    }
  }
  bool percent = i < s.size() && s[i] == '%';
  return HTMLDimension{value, percent};
}

std::optional<int64_t> parseInteger(std::string_view s) {
  if (s.empty()) return std::nullopt;
  int64_t v = 0;
  auto r = std::from_chars(s.data(), s.data() + s.size(), v);
  if (r.ec != std::errc() || r.ptr != s.data() + s.size()) return std::nullopt;
  return v;
}

std::optional<double> parseDouble(std::string_view s, size_t* consumed) {
  // std::from_chars for double is not available on this macOS SDK; use
  // strtod on a bounded, null-terminated copy of the numeric prefix. The
  // prefix is restricted to characters strtod could consume so that no
  // locale or hex/inf/nan surprises leak in.
  size_t n = 0;
  while (n < s.size()) {
    char c = s[n];
    if (isASCIIDigit(static_cast<unsigned char>(c)) || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-')
      ++n;
    else
      break;
  }
  if (n == 0) return std::nullopt;
  std::string copy(s.substr(0, n));
  const char* begin = copy.c_str();
  char* end = nullptr;
  errno = 0;
  double v = std::strtod(begin, &end);
  if (end == begin) return std::nullopt;
  if (consumed) *consumed = static_cast<size_t>(end - begin);
  return v;
}

std::string ecmaScriptNumberToString(double v) {
  if (std::isnan(v)) return "NaN";
  if (v == 0) return "0";
  if (std::isinf(v)) return v < 0 ? "-Infinity" : "Infinity";
  std::string sign;
  if (v < 0) {
    sign = "-";
    v = -v;
  }
  // Shortest digits that round-trip.
  char buf[64];
  int precision = 1;
  for (; precision <= 17; ++precision) {
    std::snprintf(buf, sizeof buf, "%.*e", precision - 1, v);
    if (std::strtod(buf, nullptr) == v) break;
  }
  // buf is d.ddddde[+-]xx ; extract digits and exponent.
  std::string digits;
  int exp10 = 0;
  {
    const char* p = buf;
    for (; *p && *p != 'e'; ++p)
      if (*p != '.') digits.push_back(*p);
    if (*p == 'e') exp10 = std::atoi(p + 1);
  }
  while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
  int k = static_cast<int>(digits.size());
  int n = exp10 + 1;  // position of decimal point relative to digits
  std::string out;
  if (k <= n && n <= 21) {
    out = digits + std::string(n - k, '0');
  } else if (0 < n && n <= 21) {
    out = digits.substr(0, n) + "." + digits.substr(n);
  } else if (-6 < n && n <= 0) {
    out = "0." + std::string(-n, '0') + digits;
  } else {
    int e = n - 1;
    std::string es = (e >= 0 ? "+" : "-") + std::to_string(std::abs(e));
    if (k == 1)
      out = digits + "e" + es;
    else
      out = digits.substr(0, 1) + "." + digits.substr(1) + "e" + es;
  }
  return sign + out;
}

std::string toHex(uint64_t v, int minDigits, bool upper) {
  const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
  std::string out;
  do {
    out.insert(out.begin(), digits[v & 15]);
    v >>= 4;
  } while (v);
  while (static_cast<int>(out.size()) < minDigits) out.insert(out.begin(), '0');
  return out;
}

}  // namespace web
