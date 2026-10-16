#include "base/utf.h"

namespace web {

CodePoint decodeUtf8(std::string_view s, size_t& i) {
  // WHATWG Encoding, "UTF-8 decoder" expressed as a one-shot function.
  const auto byte = [&](size_t k) { return static_cast<uint8_t>(s[k]); };
  uint8_t b = byte(i++);
  if (b < 0x80) return b;
  int needed;
  uint32_t cp;
  uint8_t lower = 0x80, upper = 0xBF;
  if (b >= 0xC2 && b <= 0xDF) {
    needed = 1;
    cp = b & 0x1F;
  } else if (b >= 0xE0 && b <= 0xEF) {
    if (b == 0xE0) lower = 0xA0;
    if (b == 0xED) upper = 0x9F;
    needed = 2;
    cp = b & 0x0F;
  } else if (b >= 0xF0 && b <= 0xF4) {
    if (b == 0xF0) lower = 0x90;
    if (b == 0xF4) upper = 0x8F;
    needed = 3;
    cp = b & 0x07;
  } else {
    return kReplacementCharacter;
  }
  while (needed > 0) {
    if (i >= s.size()) return kReplacementCharacter;
    uint8_t c = byte(i);
    if (c < lower || c > upper) return kReplacementCharacter;  // do not consume
    lower = 0x80;
    upper = 0xBF;
    cp = (cp << 6) | (c & 0x3F);
    ++i;
    --needed;
  }
  return cp;
}

void appendUtf8(std::string& out, CodePoint c) {
  if (isSurrogate(c) || c > kMaxCodePoint) c = kReplacementCharacter;
  if (c < 0x80) {
    out.push_back(static_cast<char>(c));
  } else if (c < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (c >> 6)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  } else if (c < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (c >> 12)));
    out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (c >> 18)));
    out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
  }
}

std::string utf16ToUtf8(std::u16string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) appendUtf8(out, decodeUtf16(s, i));
  return out;
}

std::u16string utf8ToUtf16(std::string_view s) {
  std::u16string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) appendUtf16(out, decodeUtf8(s, i));
  return out;
}

std::u16string latin1ToUtf16(std::string_view s) {
  std::u16string out(s.size(), u'\0');
  for (size_t i = 0; i < s.size(); ++i) out[i] = static_cast<char16_t>(static_cast<uint8_t>(s[i]));
  return out;
}

size_t utf16CodePointCount(std::u16string_view s) {
  size_t n = 0;
  for (size_t i = 0; i < s.size(); ++n) decodeUtf16(s, i);
  return n;
}

}  // namespace web
