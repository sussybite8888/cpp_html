// Line breaking: UAX #14 (Unicode 18.0) rules LB1-LB31 plus the CSS Text 3 tailorings of word-break and line-break.
//
// Design. The text is decoded into "elements": one base code point plus the combining marks and ZWJs LB9 glues to it,
// so every rule below sees the same sequence the specification writes its patterns over ("treat X (CM | ZWJ)* as
// X"). The pair rules then run for each boundary between two elements in specification order; the first rule that
// matches decides. Context that a rule needs beyond the neighbouring elements (the last non-space element for
// "SP*", the number pattern of LB25, the regional-indicator parity of LB30a) is carried forward incrementally, so
// the pass is linear in the text length even for pathological input.
//
// CSS tailoring (CSS Text 3 section 5.1 word-break, section 5.2 line-break) is applied inside the same loop:
//   * word-break: break-all maps AL/HL/NU (SA resolves to AL) to ID before the rules run; keep-all removes the
//     opportunities between two letter-like elements afterwards.
//   * line-break: loose resolves CJ to ID (small kana and the prolonged sound mark may start a line) and adds the
//     loose-only break opportunities; normal, strict and auto resolve CJ to NS (UAX #14 LB1); anywhere adds an
//     opportunity at every grapheme cluster boundary.
//   * The Chinese/Japanese-only opportunities need `language` to be zh/ja (CSS Text 3 section 5.2 requires the
//     writing system to be known).
// Soft hyphens: a break after U+00AD is reported as BreakOpportunity::SoftHyphen so layout can add the hyphen glyph.
#include <algorithm>

#include "base/string_utils.h"
#include "unicode/line_break.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

namespace web::unicode {

namespace {

using LB = LineBreakClass;

// One base code point with the CM/ZWJ run LB9 attaches to it.
struct Elem {
  uint32_t cp = 0;      // the base code point (U+0041 for a CM/ZWJ that LB10 resolved to AL)
  uint32_t lastCp = 0;  // the last code point of the run (LB8a looks at a trailing ZWJ, soft hyphens at U+00AD)
  size_t pos = 0;       // code unit offset of the first code point
  LB cls = LB::AL;      // class after LB1, LB10 and the word-break/line-break remapping
  bool ea = false;      // East_Asian_Width F, W or H ($EastAsian in the rules)
  bool eawWide = false; // East_Asian_Width A, F or W (the loose prefix/suffix rule)
  bool pi = false;      // General_Category Pi
  bool pf = false;      // General_Category Pf
  bool extPictCn = false;  // Extended_Pictographic and unassigned (LB30b)
  bool startPi = false;    // LB15a: an initial quotation mark in a position where it may not be followed by a break
};

enum class Decision : uint8_t { No, Allow, Mandatory };

inline bool isHardBreakBase(LB c) { return c == LB::BK || c == LB::CR || c == LB::LF || c == LB::NL; }
// LB9 does not attach CM/ZWJ to these.
inline bool resistsCombining(LB c) { return isHardBreakBase(c) || c == LB::SP || c == LB::ZW; }
inline bool isBrahmic(const Elem& e) { return e.cls == LB::AK || e.cls == LB::AS || e.cp == 0x25CC; }  // LB28a
inline bool isKoreanBlock(LB c) { return c == LB::JL || c == LB::JV || c == LB::JT || c == LB::H2 || c == LB::H3; }
// Classes CSS word-break: keep-all treats as "letters" (CSS Text 3 section 5.1: NU, AL, AI, ID and Hangul).
inline bool isKeepAllLetter(LB c) { return c == LB::AL || c == LB::HL || c == LB::NU || c == LB::ID || isKoreanBlock(c); }

bool isChineseOrJapanese(const char* language) {
  if (!language) return false;
  auto lower = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
  auto starts = [&](const char* prefix) {
    size_t n = 0;
    for (; prefix[n]; ++n)
      if (lower(language[n]) != prefix[n]) return false;
    return language[n] == '\0' || language[n] == '-' || language[n] == '_';
  };
  return starts("zh") || starts("ja") || starts("yue") || starts("cmn");
}

// UAX #14 LB1 plus LB10: the class a code point takes before the pair rules run.
LB resolveClass(uint32_t cp, const LineBreakOptions& opt, bool& isSa) {
  LB c = lineBreakClass(cp);
  isSa = false;
  switch (c) {
    case LB::AI: case LB::SG: case LB::XX: return LB::AL;
    case LB::SA:
      isSa = true;
      return (generalCategory(cp) == GeneralCategory::Mn || generalCategory(cp) == GeneralCategory::Mc) ? LB::CM : LB::AL;
    case LB::CJ: return opt.lineBreak == LineBreakMode::Loose ? LB::ID : LB::NS;  // CSS Text 3 section 5.2
    default: return c;
  }
}

struct Tailoring {
  bool cjk = false;       // language is Chinese or Japanese
  bool loose = false;
  bool normalOrLoose = false;
};

// CSS Text 3 section 5.2: break opportunities that normal/loose add to UAX #14. Only consulted for a boundary after an
// element that is not itself a barrier (spaces, opening punctuation, quotes, glue, joiners), so it never overrides
// rules LB6-LB12, LB14 or the quotation rules.
bool tailoredOpportunity(const Elem& a, const Elem& b, const Tailoring& t) {
  uint32_t c = b.cp;
  if (t.cjk && t.normalOrLoose && (c == 0x301C || c == 0x30A0)) return true;
  if (!t.loose) return false;
  if ((c == 0x2010 || c == 0x2013) && a.cls == LB::ID) return true;
  if (c == 0x3005 || c == 0x303B || c == 0x309D || c == 0x309E || c == 0x30FD || c == 0x30FE) return true;
  if (b.cls == LB::IN) return true;
  if (!t.cjk) return false;
  switch (c) {
    case 0x30FB: case 0xFF1A: case 0xFF1B: case 0xFF65: case 0x203C: case 0x2047: case 0x2048: case 0x2049:
    case 0xFF01: case 0xFF1F:
      return true;
    default:
      break;
  }
  if (b.cls == LB::PO && b.eawWide) return true;
  if (a.cls == LB::PR && a.eawWide) return true;
  return false;
}

// The pair rules LB4-LB31 over the element list. Context that is not a fixed-size window is carried by advance().
class PairScanner {
 public:
  PairScanner(const std::vector<Elem>& el, const Tailoring& tail) : el_(el), tail_(tail) { advance(0); }

  // Updates the carried state with element k (called once per element, in order).
  void advance(size_t k) {
    LB c = el_[k].cls;
    if (c != LB::SP) nsIdx_ = static_cast<long>(k);
    if (c == LB::NU) numState_ = 1;
    else if (numState_ == 1 && (c == LB::SY || c == LB::IS)) numState_ = 1;
    else if (numState_ == 1 && (c == LB::CL || c == LB::CP)) numState_ = 2;
    else numState_ = 0;
    riRun_ = c == LB::RI ? riRun_ + 1 : 0;
  }

  // The decision for the boundary between elements j-1 and j (j >= 1), before advance(j).
  Decision decide(size_t j) const {
    const Elem& a = el_[j - 1];
    const Elem& b = el_[j];
    const LB ac = a.cls, bc = b.cls;
    const LB prev2 = j >= 2 ? el_[j - 2].cls : LB::XX;  // class two elements back; XX stands for sot
    const bool atSot2 = j < 2;
    const LB nx = cls(j + 1), nx2 = cls(j + 2);  // XX stands for eot
    const bool atEot1 = j + 1 >= el_.size();
    const Elem* anchor = nsIdx_ >= 0 ? &el_[static_cast<size_t>(nsIdx_)] : nullptr;  // last non-SP element
    const LB anc = anchor ? anchor->cls : LB::XX;

    // LB4, LB5: hard breaks.
    if (ac == LB::BK) return Decision::Mandatory;
    if (ac == LB::CR && bc == LB::LF) return Decision::No;
    if (ac == LB::CR || ac == LB::LF || ac == LB::NL) return Decision::Mandatory;
    if (isHardBreakBase(bc)) return Decision::No;  // LB6
    if (bc == LB::SP || bc == LB::ZW) return Decision::No;  // LB7
    if (anchor && anc == LB::ZW) return Decision::Allow;  // LB8: ZW SP* ÷
    if (a.lastCp == 0x200D) return Decision::No;  // LB8a: ZWJ x (LB9 and LB10 were applied building the elements)
    if (bc == LB::WJ || ac == LB::WJ) return Decision::No;  // LB11
    if (ac == LB::GL) return Decision::No;  // LB12

    // CSS tailoring: extra opportunities, never across a barrier that LB11-LB19 keep non-breaking.
    if (ac != LB::SP && ac != LB::OP && ac != LB::QU && tailoredOpportunity(a, b, tail_)) return Decision::Allow;

    if (ac != LB::SP && ac != LB::HY && ac != LB::HH && bc == LB::GL) return Decision::No;  // LB12a
    if (bc == LB::CL || bc == LB::CP || bc == LB::EX || bc == LB::SY) return Decision::No;  // LB13
    if (anchor && anc == LB::OP) return Decision::No;  // LB14: OP SP* x
    if (anchor && anchor->startPi) return Decision::No;  // LB15a
    if (bc == LB::QU && b.pf &&
        (atEot1 || nx == LB::SP || nx == LB::GL || nx == LB::WJ || nx == LB::CL || nx == LB::QU || nx == LB::CP ||
         nx == LB::EX || nx == LB::IS || nx == LB::SY || isHardBreakBase(nx) || nx == LB::ZW))
      return Decision::No;  // LB15b
    if (ac == LB::SP && bc == LB::IS && nx == LB::NU) return Decision::Allow;  // LB15c
    if (bc == LB::IS) return Decision::No;  // LB15d
    if (anchor && (anc == LB::CL || anc == LB::CP) && bc == LB::NS) return Decision::No;  // LB16
    if (anchor && anc == LB::B2 && bc == LB::B2) return Decision::No;  // LB17
    if (ac == LB::SP) return Decision::Allow;  // LB18

    // From here on a is not SP, so it is also the last non-SP element.
    if (bc == LB::QU && !b.pi) return Decision::No;  // LB19
    if (ac == LB::QU && !a.pf) return Decision::No;  // LB19
    // LB19a: unless surrounded by East Asian characters, do not break either side of a quotation mark.
    if (bc == LB::QU && !a.ea) return Decision::No;
    if (bc == LB::QU && (atEot1 || !el_[j + 1].ea)) return Decision::No;
    if (ac == LB::QU && !b.ea) return Decision::No;
    if (ac == LB::QU && (atSot2 || !el_[j - 2].ea)) return Decision::No;
    if (bc == LB::CB || ac == LB::CB) return Decision::Allow;  // LB20
    if ((ac == LB::HY || ac == LB::HH) && (bc == LB::AL || bc == LB::HL) &&
        (atSot2 || prev2 == LB::BK || prev2 == LB::CR || prev2 == LB::LF || prev2 == LB::NL || prev2 == LB::SP ||
         prev2 == LB::ZW || prev2 == LB::CB || prev2 == LB::GL))
      return Decision::No;  // LB20a
    if (bc == LB::BA || bc == LB::HH || bc == LB::HY || bc == LB::NS || ac == LB::BB) return Decision::No;  // LB21
    if ((ac == LB::HY || ac == LB::HH) && prev2 == LB::HL && bc != LB::HL) return Decision::No;  // LB21a
    if (ac == LB::SY && bc == LB::HL) return Decision::No;  // LB21b
    if (bc == LB::IN) return Decision::No;  // LB22
    if ((ac == LB::AL || ac == LB::HL) && bc == LB::NU) return Decision::No;  // LB23
    if (ac == LB::NU && (bc == LB::AL || bc == LB::HL)) return Decision::No;  // LB23
    if (ac == LB::PR && (bc == LB::ID || bc == LB::EB || bc == LB::EM)) return Decision::No;  // LB23a
    if ((ac == LB::ID || ac == LB::EB || ac == LB::EM) && bc == LB::PO) return Decision::No;  // LB23a
    if ((ac == LB::PR || ac == LB::PO) && (bc == LB::AL || bc == LB::HL)) return Decision::No;  // LB24
    if ((ac == LB::AL || ac == LB::HL) && (bc == LB::PR || bc == LB::PO)) return Decision::No;  // LB24
    // LB25: numbers.
    if (numState_ != 0 && (bc == LB::PO || bc == LB::PR)) return Decision::No;  // NU (SY|IS)* [CL|CP] x PO|PR
    if ((ac == LB::PO || ac == LB::PR) && bc == LB::OP && (nx == LB::NU || (nx == LB::IS && nx2 == LB::NU)))
      return Decision::No;  // (PO|PR) x OP NU, (PO|PR) x OP IS NU
    if ((ac == LB::PO || ac == LB::PR) && bc == LB::NU) return Decision::No;
    if (ac == LB::HY && bc == LB::NU) return Decision::No;
    if (ac == LB::IS && bc == LB::NU) return Decision::No;
    if (numState_ == 1 && bc == LB::NU) return Decision::No;  // NU (SY|IS)* x NU
    // LB26, LB27: Korean syllable blocks.
    if (ac == LB::JL && (bc == LB::JL || bc == LB::JV || bc == LB::H2 || bc == LB::H3)) return Decision::No;
    if ((ac == LB::JV || ac == LB::H2) && (bc == LB::JV || bc == LB::JT)) return Decision::No;
    if ((ac == LB::JT || ac == LB::H3) && bc == LB::JT) return Decision::No;
    if (isKoreanBlock(ac) && bc == LB::PO) return Decision::No;
    if (ac == LB::PR && isKoreanBlock(bc)) return Decision::No;
    if ((ac == LB::AL || ac == LB::HL) && (bc == LB::AL || bc == LB::HL)) return Decision::No;  // LB28
    // LB28a: orthographic syllables of Brahmic scripts.
    if (ac == LB::AP && isBrahmic(b) ) return Decision::No;
    if (isBrahmic(a) && (bc == LB::VF || bc == LB::VI)) return Decision::No;
    if (ac == LB::VI && j >= 2 && isBrahmic(el_[j - 2]) && (bc == LB::AK || b.cp == 0x25CC)) return Decision::No;
    if (isBrahmic(a) && isBrahmic(b) && nx == LB::VF) return Decision::No;
    if (ac == LB::IS && (bc == LB::AL || bc == LB::HL)) return Decision::No;  // LB29
    if ((ac == LB::AL || ac == LB::HL || ac == LB::NU) && bc == LB::OP && !b.ea) return Decision::No;  // LB30
    if (ac == LB::CP && !a.ea && (bc == LB::AL || bc == LB::HL || bc == LB::NU)) return Decision::No;
    if (ac == LB::RI && bc == LB::RI && (riRun_ & 1)) return Decision::No;  // LB30a
    if (bc == LB::EM && (ac == LB::EB || a.extPictCn)) return Decision::No;  // LB30b
    return Decision::Allow;  // LB31
  }

 private:
  LB cls(size_t k) const { return k < el_.size() ? el_[k].cls : LB::XX; }

  const std::vector<Elem>& el_;
  Tailoring tail_;
  long nsIdx_ = -1;      // last element whose class is not SP (the anchor of every "SP*" pattern)
  int numState_ = 0;     // LB25: 0 none, 1 = NU (SY|IS)*, 2 = NU (SY|IS)* (CL|CP)
  uint32_t riRun_ = 0;   // LB30a: regional indicators ending at the previous element
};

}  // namespace

LineBreaker::LineBreaker(StringView text, const LineBreakOptions& options) {
  const size_t n = text.size();
  marks_.assign(n + 1, static_cast<uint8_t>(BreakOpportunity::None));
  if (n == 0) return;

  const bool breakAll = options.wordBreak == WordBreakMode::BreakAll;
  const bool keepAll = options.wordBreak == WordBreakMode::KeepAll;
  Tailoring tail;
  tail.cjk = isChineseOrJapanese(options.language);
  tail.loose = options.lineBreak == LineBreakMode::Loose;
  tail.normalOrLoose = options.lineBreak == LineBreakMode::Loose || options.lineBreak == LineBreakMode::Normal ||
                       options.lineBreak == LineBreakMode::Auto;

  // ---- LB1, LB9, LB10: build the element list.
  std::vector<Elem> el;
  el.reserve(n);
  for (size_t i = 0; i < n;) {
    size_t start = i;
    uint32_t cp = decodeUtf16(text, i);
    bool sa = false;
    LB c = resolveClass(cp, options, sa);
    if ((c == LB::CM || c == LB::ZWJ) && !el.empty() && !resistsCombining(el.back().cls)) {
      el.back().lastCp = cp;  // LB9: absorbed into the preceding base
      continue;
    }
    Elem e;
    e.pos = start;
    e.lastCp = cp;
    if (c == LB::CM || c == LB::ZWJ) {
      // LB10: a CM/ZWJ with no base behaves as U+0041 (AL, Lu, Na, not pictographic).
      e.cp = 0x41;
      e.cls = LB::AL;
    } else {
      e.cp = cp;
      e.cls = c;
      EastAsianWidth w = eastAsianWidth(cp);
      e.ea = w == EastAsianWidth::F || w == EastAsianWidth::W || w == EastAsianWidth::H;
      e.eawWide = w == EastAsianWidth::A || w == EastAsianWidth::F || w == EastAsianWidth::W;
      GeneralCategory gc = generalCategory(cp);
      e.pi = gc == GeneralCategory::Pi;
      e.pf = gc == GeneralCategory::Pf;
      e.extPictCn = gc == GeneralCategory::Cn && isExtendedPictographic(cp);
      if (breakAll && (c == LB::AL || c == LB::HL || c == LB::NU)) e.cls = LB::ID;  // CSS Text 3 section 5.1
    }
    el.push_back(e);
  }

  // LB15a context: [sot BK CR LF NL OP QU GL SP ZW] [Pi & QU].
  for (size_t j = 0; j < el.size(); ++j) {
    if (el[j].cls != LB::QU || !el[j].pi) continue;
    if (j == 0) { el[j].startPi = true; continue; }
    switch (el[j - 1].cls) {
      case LB::BK: case LB::CR: case LB::LF: case LB::NL: case LB::OP: case LB::QU: case LB::GL: case LB::SP:
      case LB::ZW:
        el[j].startPi = true;
        break;
      default:
        break;
    }
  }

  // ---- Pair rules.
  PairScanner scan(el, tail);
  for (size_t j = 1; j < el.size(); ++j) {
    Decision d = scan.decide(j);
    if (d != Decision::No && keepAll && d == Decision::Allow && isKeepAllLetter(el[j - 1].cls) &&
        isKeepAllLetter(el[j].cls))
      d = Decision::No;  // CSS Text 3 section 5.1 word-break: keep-all
    marks_[el[j].pos] = static_cast<uint8_t>(d);
    scan.advance(j);
  }
  // LB3: always break at the end of text (an opportunity; mandatory only after a hard break character).
  marks_[n] = static_cast<uint8_t>(isHardBreakBase(el.back().cls) ? Decision::Mandatory : Decision::Allow);

  // ---- Post-processing shared by the CSS options.
  if (options.breakSpaces) {
    // white-space: break-spaces: every preserved space or tab may end a line (CSS Text 3 section 4.1.3).
    for (size_t i = 1; i < n; ++i)
      if ((text[i - 1] == ' ' || text[i - 1] == '\t') && marks_[i] == 0) {
        LB bc = lineBreakClass(text[i]);
        if (!isHardBreakBase(bc) && bc != LB::ZW) marks_[i] = static_cast<uint8_t>(Decision::Allow);
      }
  }
  if (options.lineBreak == LineBreakMode::Anywhere) {
    // CSS Text 3 section 5.2: a soft wrap opportunity around every typographic character unit (grapheme cluster).
    std::vector<size_t> gb = graphemeBoundaries(text);
    for (size_t k = 1; k + 1 < gb.size(); ++k) {
      size_t i = gb[k];
      if (marks_[i]) continue;
      size_t p = i;
      uint32_t cp = decodeUtf16(text, p);
      LB c = lineBreakClass(cp);
      if (isHardBreakBase(c) || c == LB::ZW) continue;
      if ((c == LB::SP || cp == '\t') && !options.breakSpaces) continue;
      marks_[i] = static_cast<uint8_t>(Decision::Allow);
    }
  }
  // Soft hyphens (CSS Text 3 section 5.2: hyphens: manual): the opportunity after U+00AD is reported separately so
  // layout can insert the hyphen glyph; with hyphens: none it is not an opportunity at all.
  for (size_t i = 1; i <= n; ++i) {
    if (text[i - 1] != 0x00AD || marks_[i] != static_cast<uint8_t>(Decision::Allow)) continue;
    marks_[i] = static_cast<uint8_t>(options.allowSoftHyphen ? BreakOpportunity::SoftHyphen : BreakOpportunity::None);
  }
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

// Hyphenation points are the explicit soft hyphens only: this engine ships no pattern dictionaries, so `hyphens: auto`
// has nothing to add (CSS Text 3 section 6.1 allows a UA without a dictionary for the language to do exactly that).
// Positions are code unit indices just after each U+00AD that has a letter before it and something after it.
std::vector<size_t> hyphenationPoints(StringView word, const char*) {
  std::vector<size_t> points;
  for (size_t i = 2; i < word.size(); ++i)
    if (word[i - 1] == 0x00AD && word[i - 2] != 0x00AD) points.push_back(i);
  return points;
}

}  // namespace web::unicode
