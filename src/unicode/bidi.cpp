// Owner: unicode-bidi-norm. UAX #9 bidi stub. Moved verbatim from unicode_stubs.cpp by w0-lower-modules;
// the owning package replaces this file with the real algorithm (LTR-only bidi until then).
#include <algorithm>
#include "base/string_utils.h"
#include "unicode/bidi.h"
#include "unicode/properties.h"

namespace web::unicode {

Direction detectBaseDirection(StringView text, bool* foundStrong) {
  for (size_t i = 0; i < text.size();) {
    uint32_t cp = decodeUtf16(text, i);
    BidiClass b = bidiClass(cp);
    if (b == BidiClass::L) {
      if (foundStrong) *foundStrong = true;
      return Direction::Ltr;
    }
    if (b == BidiClass::R || b == BidiClass::AL) {
      if (foundStrong) *foundStrong = true;
      return Direction::Rtl;
    }
  }
  if (foundStrong) *foundStrong = false;
  return Direction::Ltr;
}

BidiParagraph resolveLevels(StringView paragraph, const Direction* forced) {
  BidiParagraph p;
  p.baseDirection = forced ? *forced : detectBaseDirection(paragraph);
  uint8_t base = p.baseDirection == Direction::Rtl ? 1 : 0;
  p.levels.assign(paragraph.size(), base);
  return p;
}

void resetTrailingWhitespaceLevels(StringView text, std::vector<uint8_t>& levels, size_t start, size_t end,
                                   uint8_t paragraphLevel) {
  size_t i = std::min(end, levels.size());
  while (i > start && isASCIIWhitespace(text[i - 1])) levels[--i] = paragraphLevel;
}

std::vector<VisualRun> reorderLine(const std::vector<uint8_t>& levels, size_t start, size_t end) {
  std::vector<VisualRun> runs;
  if (start >= end) return runs;
  size_t runStart = start;
  for (size_t i = start + 1; i <= end; ++i) {
    if (i == end || levels[i] != levels[runStart]) {
      runs.push_back({runStart, i, levels[runStart]});
      runStart = i;
    }
  }
  // L2: reverse runs at each level from the highest down to the lowest odd.
  uint8_t maxLevel = 0, minOdd = 255;
  for (const VisualRun& r : runs) {
    maxLevel = std::max(maxLevel, r.level);
    if (r.level & 1) minOdd = std::min(minOdd, r.level);
  }
  for (int lvl = maxLevel; lvl >= 1 && lvl >= static_cast<int>(minOdd); --lvl) {
    size_t i = 0;
    while (i < runs.size()) {
      if (runs[i].level < lvl) {
        ++i;
        continue;
      }
      size_t j = i;
      while (j < runs.size() && runs[j].level >= lvl) ++j;
      std::reverse(runs.begin() + static_cast<long>(i), runs.begin() + static_cast<long>(j));
      i = j;
    }
  }
  return runs;
}

}  // namespace web::unicode
