// Owner: unicode-segmentation. UAX #29 segmentation stub. Moved verbatim from unicode_stubs.cpp by w0-lower-modules;
// the owning package replaces this file with the real algorithm (one cluster per code point until then).
#include "base/string_utils.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::unicode {

std::vector<size_t> graphemeBoundaries(StringView text) {
  std::vector<size_t> out{0};
  for (size_t i = 0; i < text.size();) {
    decodeUtf16(text, i);
    // Attach combining marks, ZWJ sequences and variation selectors to the base.
    while (i < text.size()) {
      size_t j = i;
      uint32_t cp = decodeUtf16(text, j);
      GraphemeBreak g = graphemeBreak(cp);
      if (g == GraphemeBreak::Extend || g == GraphemeBreak::ZWJ || g == GraphemeBreak::SpacingMark || isVariationSelector(cp))
        i = j;
      else
        break;
    }
    out.push_back(i);
  }
  if (out.size() == 1 && !text.empty()) out.push_back(text.size());
  return out;
}

size_t nextGraphemeBoundary(StringView text, size_t i) {
  auto b = graphemeBoundaries(text);
  for (size_t x : b)
    if (x > i) return x;
  return text.size();
}

size_t previousGraphemeBoundary(StringView text, size_t i) {
  auto b = graphemeBoundaries(text);
  size_t best = 0;
  for (size_t x : b)
    if (x < i) best = x;
  return best;
}

bool isGraphemeBoundary(StringView text, size_t i) {
  for (size_t x : graphemeBoundaries(text))
    if (x == i) return true;
  return false;
}

std::vector<size_t> wordBoundaries(StringView text) {
  std::vector<size_t> out{0};
  for (size_t i = 1; i <= text.size(); ++i) {
    bool prevWord = isASCIIAlphanumeric(text[i - 1]) || text[i - 1] >= 0x80;
    bool curWord = i < text.size() && (isASCIIAlphanumeric(text[i]) || text[i] >= 0x80);
    if (i == text.size() || prevWord != curWord) out.push_back(i);
  }
  return out;
}

std::vector<size_t> sentenceBoundaries(StringView text) { return {0, text.size()}; }

bool isWordLike(StringView text, size_t start, size_t end) {
  for (size_t i = start; i < end && i < text.size();) {
    uint32_t cp = decodeUtf16(text, i);
    if (isLetter(cp) || isNumber(cp)) return true;
  }
  return false;
}

}  // namespace web::unicode
