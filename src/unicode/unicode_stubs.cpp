// Stubs for the unicode algorithms owned by work packages (normalization,
// bidi, line breaking, segmentation, IDNA). Each returns the simplest
// spec-shaped answer so dependent code runs: LTR-only bidi, breaks at
// spaces, one cluster per code point, identity normalization, ASCII IDNA.
#include <algorithm>

#include "base/string_utils.h"
#include "unicode/bidi.h"
#include "unicode/idna.h"
#include "unicode/line_break.h"
#include "unicode/normalize.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::unicode {

// --- normalize ---------------------------------------------------------------------
String normalize(const String& s, NormalizationForm) { return s; }
bool isNormalized(const String&, NormalizationForm) { return true; }
void decompose(uint32_t cp, bool, std::u16string& out) { appendUtf16(out, cp); }
uint32_t composePair(uint32_t, uint32_t) { return 0; }

// --- bidi -----------------------------------------------------------------------------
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

// --- line breaking ---------------------------------------------------------------
LineBreaker::LineBreaker(StringView text, const LineBreakOptions& options) {
  marks_.assign(text.size() + 1, static_cast<uint8_t>(BreakOpportunity::None));
  for (size_t i = 1; i <= text.size(); ++i) {
    char16_t prev = text[i - 1];
    if (prev == '\n') marks_[i] = static_cast<uint8_t>(BreakOpportunity::Mandatory);
    else if (prev == ' ' || prev == '\t' || prev == 0x200B) {
      if (i < text.size() && (text[i] == ' ' || text[i] == '\t') && !options.breakSpaces) continue;
      marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    } else if (prev == 0x00AD && options.allowSoftHyphen) {
      marks_[i] = static_cast<uint8_t>(BreakOpportunity::SoftHyphen);
    } else if (prev == '-' && i < text.size() && isASCIIAlpha(text[i])) {
      marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    } else if (options.wordBreak == WordBreakMode::BreakAll || options.lineBreak == LineBreakMode::Anywhere) {
      if (i < text.size() && !isTrailSurrogate(text[i])) marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    } else if (i < text.size()) {
      // CJK ideographs break anywhere in UAX #14 (ID class).
      size_t k = i;
      uint32_t next = decodeUtf16(text, k);
      size_t p = i;
      uint32_t prevCp = decodeUtf16Backward(text, p);
      if (lineBreakClass(prevCp) == LineBreakClass::ID || lineBreakClass(next) == LineBreakClass::ID)
        if (!isTrailSurrogate(text[i])) marks_[i] = static_cast<uint8_t>(BreakOpportunity::Allowed);
    }
  }
  if (!text.empty()) marks_[text.size()] = static_cast<uint8_t>(BreakOpportunity::Allowed);
}

size_t LineBreaker::next(size_t i) const {
  for (size_t j = i + 1; j < marks_.size(); ++j)
    if (marks_[j]) return j;
  return marks_.empty() ? 0 : marks_.size() - 1;
}

size_t LineBreaker::previous(size_t i) const {
  for (size_t j = std::min(i, marks_.size() - 1) + 1; j-- > 1;)
    if (marks_[j]) return j;
  return 0;
}

std::vector<size_t> hyphenationPoints(StringView, const char*) { return {}; }

// --- segmentation ----------------------------------------------------------------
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

// --- IDNA --------------------------------------------------------------------------
std::optional<std::string> domainToASCII(const String& domain, bool) {
  std::string out;
  for (char16_t c : domain.view()) {
    if (c >= 0x80) return std::nullopt;  // non-ASCII: unicode-idna package
    out.push_back(static_cast<char>(toASCIILower(c)));
  }
  return out;
}

std::optional<String> domainToUnicode(std::string_view ascii, bool) { return String::fromLatin1(ascii); }
std::optional<std::string> punycodeEncode(StringView) { return std::nullopt; }
std::optional<String> punycodeDecode(std::string_view) { return std::nullopt; }

}  // namespace web::unicode
