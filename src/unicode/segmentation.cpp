// Text segmentation: UAX #29 (Unicode 18.0) grapheme clusters, word boundaries and sentence boundaries.
//
// All three algorithms work on UTF-16 text and report code-unit offsets. A lone surrogate is one code point (so
// untrusted input never needs repair first). Properties come from the generated UCD tables (unicode/properties.h);
// the one property the tables lack, Indic_Conjunct_Break (UAX #44, DerivedCoreProperties.txt), is embedded below for
// rule GB9c.
#include <algorithm>
#include <cstdint>

#include "base/string_utils.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::unicode {

namespace {

// --------------------------------------------------------------------------------------------------------------------
// Indic_Conjunct_Break (UAX #44 section "Indic_Conjunct_Break", values Consonant and Linker). InCB=Extend is derived:
// Grapheme_Cluster_Break in {Extend, ZWJ} minus U+200C minus the linkers (checked against DerivedCoreProperties.txt).
struct CpRange {
  uint32_t first, last;
};

constexpr CpRange kInCBConsonant[] = {
    {0x915, 0x939}, {0x958, 0x95F}, {0x978, 0x97F}, {0x995, 0x9A8}, {0x9AA, 0x9B0}, {0x9B2, 0x9B2}, {0x9B6, 0x9B9},
    {0x9DC, 0x9DD}, {0x9DF, 0x9DF}, {0x9F0, 0x9F1}, {0xA95, 0xAA8}, {0xAAA, 0xAB0}, {0xAB2, 0xAB3}, {0xAB5, 0xAB9},
    {0xAF9, 0xAF9}, {0xB15, 0xB28}, {0xB2A, 0xB30}, {0xB32, 0xB33}, {0xB35, 0xB39}, {0xB5C, 0xB5D}, {0xB5F, 0xB5F},
    {0xB71, 0xB71}, {0xC15, 0xC28}, {0xC2A, 0xC39}, {0xC58, 0xC5A}, {0xD15, 0xD3A}, {0x1000, 0x102A},
    {0x103F, 0x103F}, {0x1050, 0x1055}, {0x105A, 0x105D}, {0x1061, 0x1061}, {0x1065, 0x1066}, {0x106E, 0x1070},
    {0x1075, 0x1081}, {0x108E, 0x108E}, {0x1780, 0x17B3}, {0x1A20, 0x1A54}, {0x1B0B, 0x1B0C}, {0x1B13, 0x1B33},
    {0x1B45, 0x1B4C}, {0x1B83, 0x1BA0}, {0x1BAE, 0x1BAF}, {0x1BBB, 0x1BBD}, {0xA989, 0xA98B}, {0xA98F, 0xA9B2},
    {0xA9E0, 0xA9E4}, {0xA9E7, 0xA9EF}, {0xA9FA, 0xA9FE}, {0xAA60, 0xAA6F}, {0xAA71, 0xAA73}, {0xAA7A, 0xAA7A},
    {0xAA7E, 0xAA7F}, {0xAAE0, 0xAAEA}, {0xABC0, 0xABDA}, {0x10A00, 0x10A00}, {0x10A10, 0x10A13}, {0x10A15, 0x10A17},
    {0x10A19, 0x10A35}, {0x11103, 0x11126}, {0x11144, 0x11144}, {0x11147, 0x11147}, {0x11380, 0x11389},
    {0x1138B, 0x1138B}, {0x1138E, 0x1138E}, {0x11390, 0x113B5}, {0x11900, 0x11906}, {0x11909, 0x11909},
    {0x1190C, 0x11913}, {0x11915, 0x11916}, {0x11918, 0x1192F}, {0x11A00, 0x11A00}, {0x11A0B, 0x11A32},
    {0x11A50, 0x11A50}, {0x11A5C, 0x11A83}, {0x11B0A, 0x11B0A}, {0x11DF1, 0x11DF1}, {0x11F04, 0x11F10},
    {0x11F12, 0x11F33},
};

constexpr CpRange kInCBLinker[] = {
    {0x94D, 0x94D}, {0x9CD, 0x9CD}, {0xACD, 0xACD}, {0xB4D, 0xB4D}, {0xC4D, 0xC4D}, {0xD4D, 0xD4D}, {0x1039, 0x1039},
    {0x17D2, 0x17D2}, {0x1A60, 0x1A60}, {0x1B44, 0x1B44}, {0x1BAB, 0x1BAB}, {0x1CF5, 0x1CF6}, {0xA9C0, 0xA9C0},
    {0xAAF6, 0xAAF6}, {0x10A3F, 0x10A3F}, {0x11133, 0x11133}, {0x113D0, 0x113D0}, {0x1193E, 0x1193E},
    {0x11A3A, 0x11A3A}, {0x11A47, 0x11A47}, {0x11A99, 0x11A99}, {0x11F42, 0x11F42},
};

template <size_t N>
bool inRanges(const CpRange (&table)[N], uint32_t cp) {
  const CpRange* it = std::upper_bound(table, table + N, cp, [](uint32_t c, const CpRange& r) { return c < r.first; });
  return it != table && cp <= (it - 1)->last;
}

// Quick reject: every InCB code point is >= U+0900.
inline bool isInCBConsonant(uint32_t cp) { return cp >= 0x900 && inRanges(kInCBConsonant, cp); }
inline bool isInCBLinker(uint32_t cp) { return cp >= 0x900 && inRanges(kInCBLinker, cp); }

// --------------------------------------------------------------------------------------------------------------------
// Grapheme clusters (UAX #29 section 3.1.1, rules GB1-GB999).

using GB = GraphemeBreak;

// Streaming decision procedure: feed code points in order; step() reports whether a boundary precedes the code point.
class GraphemeScanner {
 public:
  // The first code point of the scan. Its left edge is a boundary by the caller's choice (GB1 or a restart point).
  void start(uint32_t cp) {
    prev_ = GB::kCount;
    riCount_ = 0;
    pict_ = 0;
    incb_ = 0;
    consume(cp, graphemeBreak(cp));
  }

  bool step(uint32_t cp) {
    GB cur = graphemeBreak(cp);
    bool brk = decide(cp, cur);
    consume(cp, cur);
    return brk;
  }

 private:
  bool decide(uint32_t cp, GB cur) const {
    GB p = prev_;
    if (p == GB::CR && cur == GB::LF) return false;  // GB3
    if (p == GB::Control || p == GB::CR || p == GB::LF) return true;  // GB4
    if (cur == GB::Control || cur == GB::CR || cur == GB::LF) return true;  // GB5
    if (p == GB::L && (cur == GB::L || cur == GB::V || cur == GB::LV || cur == GB::LVT)) return false;  // GB6
    if ((p == GB::LV || p == GB::V) && (cur == GB::V || cur == GB::T)) return false;  // GB7
    if ((p == GB::LVT || p == GB::T) && cur == GB::T) return false;  // GB8
    if (cur == GB::Extend || cur == GB::ZWJ) return false;  // GB9
    if (cur == GB::SpacingMark) return false;  // GB9a
    if (p == GB::Prepend) return false;  // GB9b
    if (incb_ == 1 && isInCBConsonant(cp)) return false;  // GB9c (Unicode 18: Linker Extend* x Consonant)
    if (pict_ == 2 && isExtendedPictographic(cp)) return false;  // GB11
    if (p == GB::Regional_Indicator && cur == GB::Regional_Indicator && (riCount_ & 1)) return false;  // GB12, GB13
    return true;  // GB999
  }

  void consume(uint32_t cp, GB cur) {
    riCount_ = (cur == GB::Regional_Indicator) ? (prev_ == GB::Regional_Indicator ? riCount_ + 1 : 1) : 0;
    // GB11 state: 0 none, 1 = ExtPict Extend*, 2 = ExtPict Extend* ZWJ.
    if (isExtendedPictographic(cp)) pict_ = 1;
    else if (pict_ == 1 && cur == GB::Extend) pict_ = 1;
    else if (pict_ == 1 && cur == GB::ZWJ) pict_ = 2;
    else pict_ = 0;
    // GB9c state: 1 = \p{InCB=Linker} \p{InCB=Extend}* so far, else 0.
    if (isInCBLinker(cp)) incb_ = 1;
    else if ((cur == GB::Extend || cur == GB::ZWJ) && cp != 0x200C) { /* InCB=Extend: state unchanged */ }
    else incb_ = 0;
    prev_ = cur;
  }

  GB prev_ = GB::kCount;
  uint32_t riCount_ = 0;
  uint8_t pict_ = 0, incb_ = 0;
};

// True when a boundary before the code point at `pos` is certain and the scanner state at `pos` does not depend on
// anything before it, so scanning can restart there. Holds when the code point is a plain "Other"/control character
// (no rule glues it to its left neighbour and it starts no multi-code-point state) and the left neighbour neither
// glues rightwards (Prepend) nor pairs with a following LF (CR).
bool isRestartPoint(StringView text, size_t pos) {
  if (pos == 0) return true;
  size_t i = pos;
  uint32_t cur = decodeUtf16(text, i);
  GB g = graphemeBreak(cur);
  size_t j = pos;
  uint32_t prevCp = decodeUtf16Backward(text, j);
  GB p = graphemeBreak(prevCp);
  if (p == GB::Control || p == GB::LF) return true;
  if (p == GB::CR) return g != GB::LF;
  if (p == GB::Prepend) return false;
  bool plain = g == GB::Other || g == GB::Control || g == GB::CR || g == GB::LF;
  return plain && !isExtendedPictographic(cur) && !isInCBConsonant(cur);
}

// Largest restart point <= pos (pos is a code point start). Cost is the length of the longest glued run before pos.
size_t restartPointAtOrBefore(StringView text, size_t pos) {
  while (pos > 0 && !isRestartPoint(text, pos)) {
    size_t j = pos;
    decodeUtf16Backward(text, j);
    pos = j;
  }
  return pos;
}

// Start of the code point containing unit index i (i < size).
size_t codePointStart(StringView text, size_t i) {
  if (i > 0 && isTrailSurrogate(text[i]) && isLeadSurrogate(text[i - 1])) return i - 1;
  return i;
}

}  // namespace

std::vector<size_t> graphemeBoundaries(StringView text) {
  std::vector<size_t> out{0};
  if (text.empty()) return out;
  GraphemeScanner scanner;
  size_t i = 0;
  scanner.start(decodeUtf16(text, i));
  while (i < text.size()) {
    size_t start = i;
    uint32_t cp = decodeUtf16(text, i);
    if (scanner.step(cp)) out.push_back(start);
  }
  out.push_back(text.size());
  return out;
}

size_t nextGraphemeBoundary(StringView text, size_t i) {
  if (i >= text.size()) return text.size();
  size_t target = codePointStart(text, i);
  size_t pos = restartPointAtOrBefore(text, target);
  GraphemeScanner scanner;
  size_t cur = pos;
  scanner.start(decodeUtf16(text, cur));
  // Scan forward: the first boundary strictly after `target` ends the cluster containing i.
  while (cur < text.size()) {
    size_t start = cur;
    uint32_t cp = decodeUtf16(text, cur);
    if (scanner.step(cp) && start > target) return start;
  }
  return text.size();
}

size_t previousGraphemeBoundary(StringView text, size_t i) {
  if (i == 0 || text.empty()) return 0;
  if (i > text.size()) i = text.size();
  // The answer is the last boundary strictly before i; it starts at or before the code point holding unit i-1.
  size_t last = codePointStart(text, i - 1);
  size_t pos = restartPointAtOrBefore(text, last);
  GraphemeScanner scanner;
  size_t cur = pos;
  scanner.start(decodeUtf16(text, cur));
  size_t best = pos;
  while (cur < i) {
    size_t start = cur;
    uint32_t cp = decodeUtf16(text, cur);
    if (scanner.step(cp) && start < i) best = start;
  }
  return best;
}

bool isGraphemeBoundary(StringView text, size_t i) {
  if (i == 0 || i == text.size()) return true;
  if (i > text.size()) return false;
  if (codePointStart(text, i) != i) return false;
  size_t pos = restartPointAtOrBefore(text, i);
  if (pos == i) return true;
  GraphemeScanner scanner;
  size_t cur = pos;
  scanner.start(decodeUtf16(text, cur));
  while (cur <= i && cur < text.size()) {
    size_t start = cur;
    uint32_t cp = decodeUtf16(text, cur);
    bool brk = scanner.step(cp);
    if (start == i) return brk;
  }
  return false;
}

// --------------------------------------------------------------------------------------------------------------------
// Words (UAX #29 section 4.1.1, rules WB1-WB999).

namespace {

using WB = WordBreak;

struct WordElem {
  size_t pos;       // code unit offset of the element's first code point
  WB cls;           // class of the base code point (WB4: trailing Extend/Format/ZWJ are absorbed)
  WB lastRaw;       // class of the element's last raw code point (WB3c, WB3d work on raw adjacency)
  bool pict;        // base code point is Extended_Pictographic
};

inline bool isNewlineClass(WB c) { return c == WB::CR || c == WB::LF || c == WB::Newline; }
inline bool isIgnorableClass(WB c) { return c == WB::Extend || c == WB::Format || c == WB::ZWJ; }
inline bool isAHLetter(WB c) { return c == WB::ALetter || c == WB::Hebrew_Letter; }
inline bool isMidNumLetQ(WB c) { return c == WB::MidNumLet || c == WB::Single_Quote; }

}  // namespace

std::vector<size_t> wordBoundaries(StringView text) {
  std::vector<size_t> out{0};
  if (text.empty()) return out;

  // WB4: X (Extend | Format | ZWJ)* -> X, except after sot, CR, LF and Newline.
  std::vector<WordElem> el;
  el.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    size_t start = i;
    uint32_t cp = decodeUtf16(text, i);
    WB c = wordBreak(cp);
    if (isIgnorableClass(c) && !el.empty() && !isNewlineClass(el.back().cls)) {
      el.back().lastRaw = c;  // absorbed by the previous element (a CR/LF/Newline element never absorbs)
      continue;
    }
    el.push_back({start, c, c, isExtendedPictographic(cp)});
  }

  // Regional indicator run length ending at each element (WB15, WB16).
  std::vector<uint32_t> riRun(el.size(), 0);
  for (size_t k = 0; k < el.size(); ++k)
    if (el[k].cls == WB::Regional_Indicator) riRun[k] = (k > 0 ? riRun[k - 1] : 0) + 1;

  auto at = [&](size_t k) -> WB { return k < el.size() ? el[k].cls : WB::kCount; };

  for (size_t j = 1; j < el.size(); ++j) {
    WB a = el[j - 1].cls, b = el[j].cls;
    bool brk = true;
    WB a2 = j >= 2 ? el[j - 2].cls : WB::kCount;  // the element before a
    WB next = at(j + 1);                           // the element after b
    if (a == WB::CR && b == WB::LF) brk = false;  // WB3
    else if (isNewlineClass(a)) brk = true;       // WB3a
    else if (isNewlineClass(b)) brk = true;       // WB3b
    else if (el[j - 1].lastRaw == WB::ZWJ && el[j].pict) brk = false;  // WB3c
    else if (el[j - 1].lastRaw == WB::WSegSpace && b == WB::WSegSpace) brk = false;  // WB3d
    else if (isAHLetter(a) && isAHLetter(b)) brk = false;  // WB5
    else if (isAHLetter(a) && (b == WB::MidLetter || isMidNumLetQ(b)) && isAHLetter(next)) brk = false;  // WB6
    else if ((a == WB::MidLetter || isMidNumLetQ(a)) && isAHLetter(b) && isAHLetter(a2)) brk = false;  // WB7
    else if (a == WB::Hebrew_Letter && b == WB::Single_Quote) brk = false;  // WB7a
    else if (a == WB::Hebrew_Letter && b == WB::Double_Quote && next == WB::Hebrew_Letter) brk = false;  // WB7b
    else if (a == WB::Double_Quote && a2 == WB::Hebrew_Letter && b == WB::Hebrew_Letter) brk = false;  // WB7c
    else if (a == WB::Numeric && b == WB::Numeric) brk = false;  // WB8
    else if (isAHLetter(a) && b == WB::Numeric) brk = false;  // WB9
    else if (a == WB::Numeric && isAHLetter(b)) brk = false;  // WB10
    else if ((a == WB::MidNum || isMidNumLetQ(a)) && a2 == WB::Numeric && b == WB::Numeric) brk = false;  // WB11
    else if (a == WB::Numeric && (b == WB::MidNum || isMidNumLetQ(b)) && next == WB::Numeric) brk = false;  // WB12
    else if (a == WB::Katakana && b == WB::Katakana) brk = false;  // WB13
    else if ((isAHLetter(a) || a == WB::Numeric || a == WB::Katakana || a == WB::ExtendNumLet) &&
             b == WB::ExtendNumLet) brk = false;  // WB13a
    else if (a == WB::ExtendNumLet && (isAHLetter(b) || b == WB::Numeric || b == WB::Katakana)) brk = false;  // WB13b
    else if (a == WB::Regional_Indicator && b == WB::Regional_Indicator && (riRun[j - 1] & 1)) brk = false;  // WB15, WB16
    // WB999: otherwise break.
    if (brk) out.push_back(el[j].pos);
  }
  out.push_back(text.size());  // WB2
  return out;
}

// --------------------------------------------------------------------------------------------------------------------
// Sentences (UAX #29 section 5.1.1, rules SB1-SB998).

namespace {

using SB = SentenceBreak;

struct SentenceElem {
  size_t pos;
  SB cls;
};

inline bool isParaSep(SB c) { return c == SB::Sep || c == SB::CR || c == SB::LF; }
inline bool isSATerm(SB c) { return c == SB::STerm || c == SB::ATerm; }

}  // namespace

std::vector<size_t> sentenceBoundaries(StringView text) {
  std::vector<size_t> out{0};
  if (text.empty()) return out;

  // SB5: X (Extend | Format)* -> X, except after sot and ParaSep.
  std::vector<SentenceElem> el;
  el.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    size_t start = i;
    uint32_t cp = decodeUtf16(text, i);
    SB c = sentenceBreak(cp);
    if ((c == SB::Extend || c == SB::Format) && !el.empty() && !isParaSep(el.back().cls)) continue;
    el.push_back({start, c});
  }

  // nextSig[j]: first element index >= j whose class ends the SB8 look-ahead run, i.e. is in
  // OLetter | Upper | Lower | ParaSep | SATerm (el.size() when none).
  std::vector<uint32_t> nextSig(el.size() + 1, static_cast<uint32_t>(el.size()));
  for (size_t j = el.size(); j-- > 0;) {
    SB c = el[j].cls;
    bool sig = c == SB::OLetter || c == SB::Upper || c == SB::Lower || isParaSep(c) || isSATerm(c);
    nextSig[j] = sig ? static_cast<uint32_t>(j) : nextSig[j + 1];
  }

  // State after the elements before j: 0 none, 1 = SATerm Close*, 2 = SATerm Close* Sp+. `aterm` tells whether the
  // SATerm is an ATerm (SB8 applies only then).
  int state = 0;
  bool aterm = false;
  auto advance = [&](SB c) {
    if (isSATerm(c)) { state = 1; aterm = c == SB::ATerm; }
    else if (c == SB::Close && state == 1) { /* stays */ }
    else if (c == SB::Sp && state >= 1) state = 2;
    else state = 0;
  };
  advance(el[0].cls);

  for (size_t j = 1; j < el.size(); ++j) {
    SB a = el[j - 1].cls, b = el[j].cls;
    bool brk = false;
    if (a == SB::CR && b == SB::LF) brk = false;  // SB3
    else if (isParaSep(a)) brk = true;            // SB4
    else if (a == SB::ATerm && b == SB::Numeric) brk = false;  // SB6
    else if (a == SB::ATerm && b == SB::Upper && j >= 2 && (el[j - 2].cls == SB::Upper || el[j - 2].cls == SB::Lower))
      brk = false;  // SB7
    else if (state >= 1 && aterm && nextSig[j] < el.size() && el[nextSig[j]].cls == SB::Lower) brk = false;  // SB8
    else if (state >= 1 && (b == SB::SContinue || isSATerm(b))) brk = false;  // SB8a
    else if (state == 1 && (b == SB::Close || b == SB::Sp || isParaSep(b))) brk = false;  // SB9
    else if (state >= 1 && (b == SB::Sp || isParaSep(b))) brk = false;  // SB10
    else if (state >= 1) brk = true;  // SB11
    // SB998: otherwise no break.
    if (brk) out.push_back(el[j].pos);
    advance(b);
  }
  out.push_back(text.size());  // SB2
  return out;
}

bool isWordLike(StringView text, size_t start, size_t end) {
  if (end > text.size()) end = text.size();
  // ICU's word-break rule status "none" covers spaces, punctuation, symbols and emoji; letters, numbers,
  // ideographs and kana (all Lo) are word-like.
  for (size_t i = start; i < end;) {
    uint32_t cp = decodeUtf16(text, i);
    if (isLetter(cp) || isNumber(cp) || isIdeographic(cp)) return true;
  }
  return false;
}

}  // namespace web::unicode
