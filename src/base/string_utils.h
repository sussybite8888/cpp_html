// Character classes and number parsing shared by the HTML, CSS and URL
// specifications (all operate on code units / code points, not locales).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "base/string.h"

namespace web {

// HTML/Infra "ASCII whitespace": TAB, LF, FF, CR, SPACE.
constexpr bool isASCIIWhitespace(uint32_t c) { return c == 0x09 || c == 0x0A || c == 0x0C || c == 0x0D || c == 0x20; }
constexpr bool isASCIIDigit(uint32_t c) { return c >= '0' && c <= '9'; }
constexpr bool isASCIIHexDigit(uint32_t c) { return isASCIIDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
constexpr bool isASCIIUpper(uint32_t c) { return c >= 'A' && c <= 'Z'; }
constexpr bool isASCIILower(uint32_t c) { return c >= 'a' && c <= 'z'; }
constexpr bool isASCIIAlpha(uint32_t c) { return isASCIIUpper(c) || isASCIILower(c); }
constexpr bool isASCIIAlphanumeric(uint32_t c) { return isASCIIAlpha(c) || isASCIIDigit(c); }
constexpr bool isASCII(uint32_t c) { return c < 0x80; }
constexpr uint32_t toASCIILower(uint32_t c) { return isASCIIUpper(c) ? c + 32 : c; }
constexpr uint32_t toASCIIUpper(uint32_t c) { return isASCIILower(c) ? c - 32 : c; }
constexpr int hexDigitValue(uint32_t c) {
  if (isASCIIDigit(c)) return static_cast<int>(c - '0');
  if (c >= 'a' && c <= 'f') return static_cast<int>(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return static_cast<int>(c - 'A' + 10);
  return -1;
}
// Infra "C0 control or space", "control", "noncharacter".
constexpr bool isC0Control(uint32_t c) { return c <= 0x1F; }
constexpr bool isControl(uint32_t c) { return isC0Control(c) || (c >= 0x7F && c <= 0x9F); }
constexpr bool isNoncharacter(uint32_t c) {
  return (c >= 0xFDD0 && c <= 0xFDEF) || ((c & 0xFFFE) == 0xFFFE && c <= 0x10FFFF);
}

bool equalIgnoringASCIICase(StringView a, StringView b);
bool equalIgnoringASCIICase(std::string_view a, std::string_view b);
std::string toASCIILowerString(std::string_view s);
std::string toASCIIUpperString(std::string_view s);
std::string stripASCIIWhitespace(std::string_view s);

// HTML "rules for parsing integers" / "non-negative integers" / "floating-
// point number values". Return nullopt on error.
std::optional<int> parseHTMLInteger(StringView s);
std::optional<unsigned> parseHTMLNonNegativeInteger(StringView s);
std::optional<double> parseHTMLFloatingPointNumber(StringView s);
// HTML "rules for parsing dimension values" (width/height presentational
// attributes): value and whether it is a percentage.
struct HTMLDimension {
  double value;
  bool isPercentage;
};
std::optional<HTMLDimension> parseHTMLDimension(StringView s);
// Strict parse of a decimal integer string (no whitespace, optional sign).
std::optional<int64_t> parseInteger(std::string_view s);

// ECMAScript Number::toString (shortest round-trip representation, with the
// exponent rules of ES2023 6.1.6.1.20). Used for IDL double -> DOMString.
std::string ecmaScriptNumberToString(double v);
// strtod on a string_view without locale effects; returns nullopt if no
// digits were consumed.
std::optional<double> parseDouble(std::string_view s, size_t* consumed = nullptr);

// Hex formatting helpers.
std::string toHex(uint64_t v, int minDigits = 1, bool upper = true);

}  // namespace web
