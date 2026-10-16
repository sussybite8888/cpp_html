// UTF-8 / UTF-16 primitives shared by every module.
//
// The engine's text model: DOM text is UTF-16 (web::String); bytes, URLs,
// file paths and most I/O are UTF-8 std::string. Lone surrogates are legal in
// UTF-16 strings (they are in the DOM) and are replaced by U+FFFD only when
// converting to UTF-8 for output.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace web {

using CodePoint = uint32_t;
constexpr CodePoint kReplacementCharacter = 0xFFFD;
constexpr CodePoint kMaxCodePoint = 0x10FFFF;

constexpr bool isLeadSurrogate(uint32_t c) { return (c & 0xFC00) == 0xD800; }
constexpr bool isTrailSurrogate(uint32_t c) { return (c & 0xFC00) == 0xDC00; }
constexpr bool isSurrogate(uint32_t c) { return (c & 0xF800) == 0xD800; }
constexpr bool isScalarValue(uint32_t c) { return c <= kMaxCodePoint && !isSurrogate(c); }
constexpr CodePoint combineSurrogates(uint32_t lead, uint32_t trail) {
  return 0x10000 + ((lead - 0xD800) << 10) + (trail - 0xDC00);
}
constexpr char16_t leadSurrogate(CodePoint c) { return static_cast<char16_t>(0xD800 + ((c - 0x10000) >> 10)); }
constexpr char16_t trailSurrogate(CodePoint c) { return static_cast<char16_t>(0xDC00 + ((c - 0x10000) & 0x3FF)); }

// Reads the code point at s[i], advancing i by 1 or 2 units. A lone surrogate
// is returned as itself (its value is in the surrogate range).
inline CodePoint decodeUtf16(std::u16string_view s, size_t& i) {
  char16_t c = s[i++];
  if (isLeadSurrogate(c) && i < s.size() && isTrailSurrogate(s[i])) return combineSurrogates(c, s[i++]);
  return c;
}

// Reads the code point ending at s[i-1], moving i backwards.
inline CodePoint decodeUtf16Backward(std::u16string_view s, size_t& i) {
  char16_t c = s[--i];
  if (isTrailSurrogate(c) && i > 0 && isLeadSurrogate(s[i - 1])) return combineSurrogates(s[--i], c);
  return c;
}

inline void appendUtf16(std::u16string& out, CodePoint c) {
  if (c < 0x10000) {
    out.push_back(static_cast<char16_t>(c));
  } else {
    out.push_back(leadSurrogate(c));
    out.push_back(trailSurrogate(c));
  }
}

// Decodes one UTF-8 sequence per the WHATWG "UTF-8 decode" algorithm:
// invalid sequences yield U+FFFD and consume the maximal invalid prefix.
CodePoint decodeUtf8(std::string_view s, size_t& i);

void appendUtf8(std::string& out, CodePoint c);

// Conversions. UTF-16 -> UTF-8 replaces lone surrogates with U+FFFD.
std::string utf16ToUtf8(std::u16string_view s);
std::u16string utf8ToUtf16(std::string_view s);
// Latin-1 (byte == code point) to UTF-16; used for ASCII literals and
// windows-1252-ish fast paths.
std::u16string latin1ToUtf16(std::string_view s);

// Number of code points in a UTF-16 string.
size_t utf16CodePointCount(std::u16string_view s);

}  // namespace web
