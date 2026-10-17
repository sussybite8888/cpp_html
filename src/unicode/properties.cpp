#include "unicode/properties.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include "base/utf.h"

namespace web::unicode {

#include "generated/unicode/ucd_tables.inc"

namespace {
uint32_t lookupMapping(const CaseMapping* table, size_t n, uint32_t cp) {
  auto it = std::lower_bound(table, table + n, cp, [](const CaseMapping& m, uint32_t c) { return m.cp < c; });
  if (it != table + n && it->cp == cp) return it->mapped;
  return cp;
}
}  // namespace

bool isRtlScript(Script s) {
  switch (s) {
    case Script::Hebrew: case Script::Arabic: case Script::Syriac: case Script::Thaana: case Script::Nko:
    case Script::Samaritan: case Script::Mandaic: case Script::Adlam: case Script::Hanifi_Rohingya:
      return true;
    default:
      return false;
  }
}

bool isComplexScript(Script s) {
  switch (s) {
    case Script::Arabic: case Script::Syriac: case Script::Nko: case Script::Mongolian: case Script::Devanagari:
    case Script::Bengali: case Script::Gurmukhi: case Script::Gujarati: case Script::Oriya: case Script::Tamil:
    case Script::Telugu: case Script::Kannada: case Script::Malayalam: case Script::Sinhala: case Script::Thai:
    case Script::Lao: case Script::Tibetan: case Script::Myanmar: case Script::Khmer: case Script::Hebrew:
    case Script::Hangul: case Script::Javanese: case Script::Balinese: case Script::Adlam:
      return true;
    default:
      return false;
  }
}

uint32_t toLowerSimple(uint32_t cp) { return lookupMapping(kSimpleLower, kSimpleLowerCount, cp); }
uint32_t toUpperSimple(uint32_t cp) { return lookupMapping(kSimpleUpper, kSimpleUpperCount, cp); }
uint32_t toTitleSimple(uint32_t cp) { return lookupMapping(kSimpleTitle, kSimpleTitleCount, cp); }
uint32_t caseFold(uint32_t cp) { return lookupMapping(kCaseFolding, kCaseFoldingCount, cp); }
uint32_t bidiMirror(uint32_t cp) { return lookupMapping(kBidiMirrors, kBidiMirrorCount, cp); }

uint32_t bidiPairedBracket(uint32_t cp, bool& isOpen) {
  auto it = std::lower_bound(kBidiBrackets, kBidiBrackets + kBidiBracketCount, cp,
                             [](const BracketEntry& e, uint32_t c) { return e.cp < c; });
  if (it != kBidiBrackets + kBidiBracketCount && it->cp == cp) {
    isOpen = it->isOpen != 0;
    return it->pair;
  }
  return 0;
}

// ---- Full case mapping (Unicode core spec section 3.13, SpecialCasing.txt) --------------------------------------
//
// kSpecialCasing holds the unconditional multi-character mappings. The conditional ones are coded here: Final_Sigma
// (all languages) and the lt / tr / az entries, which apply only when the caller names the language.

namespace {

struct Range { uint32_t lo, hi; };

bool inRanges(const Range* r, size_t n, uint32_t cp) {
  const Range* it = std::upper_bound(r, r + n, cp, [](uint32_t c, const Range& x) { return c < x.lo; });
  return it != r && cp <= (it - 1)->hi;
}

// PropList.txt Soft_Dotted (needed for the Lithuanian After_Soft_Dotted condition).
constexpr Range kSoftDotted[] = {
    {0x69, 0x6A}, {0x12F, 0x12F}, {0x249, 0x249}, {0x268, 0x268}, {0x29D, 0x29D}, {0x2B2, 0x2B2}, {0x3F3, 0x3F3},
    {0x456, 0x456}, {0x458, 0x458}, {0x1D62, 0x1D62}, {0x1D96, 0x1D96}, {0x1DA4, 0x1DA4}, {0x1DA8, 0x1DA8},
    {0x1E2D, 0x1E2D}, {0x1ECB, 0x1ECB}, {0x2071, 0x2071}, {0x2148, 0x2149}, {0x2C7C, 0x2C7C},
    {0x1D422, 0x1D423}, {0x1D456, 0x1D457}, {0x1D48A, 0x1D48B}, {0x1D4BE, 0x1D4BF}, {0x1D4F2, 0x1D4F3},
    {0x1D526, 0x1D527}, {0x1D55A, 0x1D55B}, {0x1D58E, 0x1D58F}, {0x1D5C2, 0x1D5C3}, {0x1D5F6, 0x1D5F7},
    {0x1D62A, 0x1D62B}, {0x1D65E, 0x1D65F}, {0x1D692, 0x1D693}, {0x1DF1A, 0x1DF1A}, {0x1DF6F, 0x1DF71},
    {0x1DFD9, 0x1DFD9}, {0x1E04C, 0x1E04D}, {0x1E068, 0x1E068}};
// PropList.txt Other_Lowercase / Other_Uppercase: Cased letters outside general categories Ll / Lu / Lt.
constexpr Range kOtherCased[] = {
    {0xAA, 0xAA}, {0xBA, 0xBA}, {0x2B0, 0x2B8}, {0x2C0, 0x2C1}, {0x2E0, 0x2E4}, {0x345, 0x345}, {0x37A, 0x37A},
    {0x558, 0x558}, {0x58B, 0x58C}, {0x10FC, 0x10FC}, {0x1D2C, 0x1D6A}, {0x1D78, 0x1D78}, {0x1D9B, 0x1DBF},
    {0x207F, 0x207F}, {0x2090, 0x209F}, {0x2160, 0x217F}, {0x24B6, 0x24E9}, {0x2C7C, 0x2C7D}, {0xA69C, 0xA69D},
    {0xA770, 0xA770}, {0xA7F1, 0xA7F4}, {0xA7F8, 0xA7F9}, {0xAB5C, 0xAB5F}, {0xAB69, 0xAB69}, {0x10780, 0x10780},
    {0x10783, 0x10785}, {0x10787, 0x107B0}, {0x107B2, 0x107BF}, {0x1DFCD, 0x1DFFF}, {0x1E030, 0x1E06D},
    {0x1F130, 0x1F149}, {0x1F150, 0x1F169}, {0x1F170, 0x1F189}};

bool isCased(uint32_t cp) {
  GeneralCategory gc = generalCategory(cp);
  return gc == GeneralCategory::Lu || gc == GeneralCategory::Ll || gc == GeneralCategory::Lt ||
         inRanges(kOtherCased, std::size(kOtherCased), cp);
}

// Case_Ignorable (DerivedCoreProperties): Word_Break MidLetter / MidNumLet / Single_Quote, or Mn Me Cf Lm Sk.
bool isCaseIgnorable(uint32_t cp) {
  WordBreak wb = wordBreak(cp);
  if (wb == WordBreak::MidLetter || wb == WordBreak::MidNumLet || wb == WordBreak::Single_Quote) return true;
  GeneralCategory gc = generalCategory(cp);
  return gc == GeneralCategory::Mn || gc == GeneralCategory::Me || gc == GeneralCategory::Cf ||
         gc == GeneralCategory::Lm || gc == GeneralCategory::Sk;
}

enum class CaseLang { Other, Turkic, Lithuanian };

CaseLang caseLangFor(StringView lang) {
  if (lang.size() < 2) return CaseLang::Other;
  if (lang.size() > 2 && lang[2] != '-' && lang[2] != '_') return CaseLang::Other;
  char16_t a = lang[0] | 0x20, b = lang[1] | 0x20;  // ASCII case-insensitive primary subtag
  if ((a == 't' && b == 'r') || (a == 'a' && b == 'z')) return CaseLang::Turkic;
  if (a == 'l' && b == 't') return CaseLang::Lithuanian;
  return CaseLang::Other;
}

const SpecialCaseEntry* specialCase(uint32_t cp) {
  auto it = std::lower_bound(kSpecialCasing, kSpecialCasing + kSpecialCaseCount, cp,
                             [](const SpecialCaseEntry& e, uint32_t c) { return e.cp < c; });
  return (it != kSpecialCasing + kSpecialCaseCount && it->cp == cp) ? it : nullptr;
}

enum class CaseMode { Lower, Upper, Title };

// Context conditions of SpecialCasing.txt, evaluated over the code point array.
struct CaseContext {
  const std::vector<uint32_t>& cps;
  size_t i;

  // Final_Sigma: preceded by cased letter (+ case-ignorables) and not followed by one.
  bool finalSigma() const {
    size_t j = i;
    while (j > 0 && isCaseIgnorable(cps[j - 1])) --j;
    if (j == 0 || !isCased(cps[j - 1])) return false;
    for (size_t k = i + 1; k < cps.size(); ++k) {
      if (isCaseIgnorable(cps[k])) continue;
      return !isCased(cps[k]);
    }
    return true;
  }
  // More_Above: followed by a combining class 230 character with no intervening class 0 or 230.
  bool moreAbove() const {
    for (size_t k = i + 1; k < cps.size(); ++k) {
      uint8_t cc = combiningClass(cps[k]);
      if (cc == 230) return true;
      if (cc == 0) return false;
    }
    return false;
  }
  // After_Soft_Dotted / After_I: a Soft_Dotted (or U+0049) before, with no intervening class 0 or 230.
  bool afterBase(bool softDotted) const {
    for (size_t k = i; k-- > 0;) {
      uint32_t c = cps[k];
      if (softDotted ? inRanges(kSoftDotted, std::size(kSoftDotted), c) : c == 0x49) return true;
      uint8_t cc = combiningClass(c);
      if (cc == 0 || cc == 230) return false;
    }
    return false;
  }
  // Not_Before_Dot: not followed by U+0307 (with no intervening class 0 or 230).
  bool notBeforeDot() const {
    for (size_t k = i + 1; k < cps.size(); ++k) {
      if (cps[k] == 0x307) return false;
      uint8_t cc = combiningClass(cps[k]);
      if (cc == 0 || cc == 230) return true;
    }
    return true;
  }
};

void appendMapped(StringBuilder& out, const uint32_t* m, size_t n) {
  for (size_t k = 0; k < n && m[k]; ++k) out.appendCodePoint(m[k]);
}

// Appends the full mapping of cps[i].
void mapOne(StringBuilder& out, const std::vector<uint32_t>& cps, size_t i, CaseMode mode, CaseLang lang) {
  const uint32_t cp = cps[i];
  CaseContext ctx{cps, i};
  if (lang == CaseLang::Turkic) {  // SpecialCasing.txt: Turkish and Azeri
    if (cp == 0x0130 && mode == CaseMode::Lower) { out.appendCodePoint('i'); return; }
    if (cp == 0x0307 && mode == CaseMode::Lower && ctx.afterBase(false)) return;  // After_I: removed
    if (cp == 0x0049 && mode == CaseMode::Lower) {
      out.appendCodePoint(ctx.notBeforeDot() ? 0x0131 : 'i');
      return;
    }
    if (cp == 0x0069 && mode != CaseMode::Lower) { out.appendCodePoint(0x0130); return; }
  } else if (lang == CaseLang::Lithuanian) {  // SpecialCasing.txt: Lithuanian
    if (mode == CaseMode::Lower) {
      if ((cp == 0x49 || cp == 0x4A || cp == 0x12E) && ctx.moreAbove()) {
        out.appendCodePoint(toLowerSimple(cp));
        out.appendCodePoint(0x0307);
        return;
      }
      static const struct { uint32_t cp, accent; } kDotted[] = {{0xCC, 0x300}, {0xCD, 0x301}, {0x128, 0x303}};
      for (const auto& d : kDotted)
        if (cp == d.cp) { out.appendCodePoint('i'); out.appendCodePoint(0x307); out.appendCodePoint(d.accent); return; }
    } else if (cp == 0x0307 && ctx.afterBase(true)) {
      return;  // Remove DOT ABOVE after a soft-dotted letter when upper- or titlecasing
    }
  }
  if (mode == CaseMode::Lower && cp == 0x03A3) {  // Final_Sigma
    out.appendCodePoint(ctx.finalSigma() ? 0x03C2 : 0x03C3);
    return;
  }
  if (const SpecialCaseEntry* sc = specialCase(cp)) {
    const uint32_t* m = mode == CaseMode::Lower ? sc->lower : mode == CaseMode::Upper ? sc->upper : sc->title;
    if (m[0]) { appendMapped(out, m, 3); return; }
  }
  out.appendCodePoint(mode == CaseMode::Lower ? toLowerSimple(cp)
                      : mode == CaseMode::Upper ? toUpperSimple(cp) : toTitleSimple(cp));
}

std::vector<uint32_t> decodeAll(const String& s) {
  std::vector<uint32_t> cps;
  StringView v = s.view();
  cps.reserve(v.size());
  for (size_t i = 0; i < v.size();) cps.push_back(decodeUtf16(v, i));
  return cps;
}

String mapCase(const String& s, CaseMode mode, StringView lang) {
  StringView v = s.view();
  // ASCII fast path for languages without special rules.
  CaseLang cl = caseLangFor(lang);
  bool ascii = cl == CaseLang::Other;
  if (ascii)
    for (char16_t c : v)
      if (c >= 0x80) { ascii = false; break; }
  if (ascii) {
    StringBuilder out;
    out.reserve(v.size());
    for (char16_t c : v) {
      if (mode == CaseMode::Lower && c >= 'A' && c <= 'Z') c += 32;
      else if (mode != CaseMode::Lower && c >= 'a' && c <= 'z') c -= 32;
      out.append(c);
    }
    return out.releaseString();
  }
  std::vector<uint32_t> cps = decodeAll(s);
  StringBuilder out;
  out.reserve(v.size());
  for (size_t i = 0; i < cps.size(); ++i) mapOne(out, cps, i, mode, cl);
  return out.releaseString();
}

// Word characters for text-transform: capitalize (UAX #29 approximation: letters, numbers, marks, joiners, and
// mid-word punctuation between two word characters).
bool isWordChar(uint32_t cp) {
  return isLetter(cp) || isNumber(cp) || isMark(cp) || cp == '_' || cp == 0x200D || isJoinControl(cp);
}
bool isMidWord(uint32_t cp) {
  WordBreak wb = wordBreak(cp);
  return wb == WordBreak::MidLetter || wb == WordBreak::MidNumLet || wb == WordBreak::Single_Quote;
}

}  // namespace

String toLower(const String& s) { return mapCase(s, CaseMode::Lower, {}); }
String toUpper(const String& s) { return mapCase(s, CaseMode::Upper, {}); }
String toLower(const String& s, StringView lang) { return mapCase(s, CaseMode::Lower, lang); }
String toUpper(const String& s, StringView lang) { return mapCase(s, CaseMode::Upper, lang); }

// CSS Text 3 section 2.1.1 (text-transform: capitalize): the first typographic letter unit of each word is
// titlecased (full SpecialCasing title mappings, so ß becomes Ss and U+01C6 becomes U+01C5). Leading punctuation is
// skipped; a number starts a word without being changed.
String toTitleCaseWords(const String& s, StringView lang) {
  std::vector<uint32_t> cps = decodeAll(s);
  CaseLang cl = caseLangFor(lang);
  StringBuilder out;
  out.reserve(s.length());
  bool inWord = false;
  for (size_t i = 0; i < cps.size(); ++i) {
    uint32_t cp = cps[i];
    if (!inWord && isLetter(cp)) {
      mapOne(out, cps, i, CaseMode::Title, cl);
      inWord = true;
      continue;
    }
    out.appendCodePoint(cp);
    if (isWordChar(cp)) {
      inWord = true;
    } else if (inWord && isMidWord(cp) && i + 1 < cps.size() && isWordChar(cps[i + 1])) {
      // stays inside the word: "don't", "e.g"
    } else {
      inWord = false;
    }
  }
  return out.releaseString();
}
String toTitleCaseWords(const String& s) { return toTitleCaseWords(s, {}); }

// CSS Text 3 section 2.1.2 (text-transform: full-width): ASCII U+0020..U+007E and the Latin-1 symbols map to their
// fullwidth forms, halfwidth forms (the <narrow> compatibility decompositions of U+FF61..U+FFDC, U+FFE8..U+FFEE)
// map to their regular forms; everything else is unchanged.
String toFullWidth(const String& s) {
  StringBuilder out;
  out.reserve(s.length());
  StringView v = s.view();
  for (size_t i = 0; i < v.size();) {
    uint32_t cp = decodeUtf16(v, i);
    uint32_t r = cp;
    if (cp == 0x20) r = 0x3000;
    else if (cp > 0x20 && cp < 0x7F) r = cp + 0xFEE0;
    else if (cp == 0xA2 || cp == 0xA3) r = cp - 0xA2 + 0xFFE0;
    else if (cp == 0xA5) r = 0xFFE5;
    else if (cp == 0xAC) r = 0xFFE2;
    else if (cp == 0xAF) r = 0xFFE3;
    else if (cp == 0xA6) r = 0xFFE4;
    else if (cp == 0x20A9) r = 0xFFE6;
    else if (cp == 0xFF9E) r = 0x309B;  // halfwidth voiced / semi-voiced marks map to the spacing forms
    else if (cp == 0xFF9F) r = 0x309C;
    else if ((cp >= 0xFF61 && cp <= 0xFFDC) || (cp >= 0xFFE8 && cp <= 0xFFEE)) {
      auto it = std::lower_bound(kDecompositions, kDecompositions + kDecompositionCount, cp,
                                 [](const DecompositionEntry& e, uint32_t c) { return e.cp < c; });
      if (it != kDecompositions + kDecompositionCount && it->cp == cp && it->length == 1)
        r = kDecompositionData[it->offset];
    }
    out.appendCodePoint(r);
  }
  return out.releaseString();
}

// CSS Text 3 section 2.1.2 (text-transform: full-size-kana): small kana become the full-size letter.
String toFullSizeKana(const String& s) {
  static const CaseMapping kSmallKana[] = {  // sorted by cp
      {0x3041, 0x3042}, {0x3043, 0x3044}, {0x3045, 0x3046}, {0x3047, 0x3048}, {0x3049, 0x304A}, {0x3063, 0x3064},
      {0x3083, 0x3084}, {0x3085, 0x3086}, {0x3087, 0x3088}, {0x308E, 0x308F}, {0x3095, 0x304B}, {0x3096, 0x3051},
      {0x30A1, 0x30A2}, {0x30A3, 0x30A4}, {0x30A5, 0x30A6}, {0x30A7, 0x30A8}, {0x30A9, 0x30AA}, {0x30C3, 0x30C4},
      {0x30E3, 0x30E4}, {0x30E5, 0x30E6}, {0x30E7, 0x30E8}, {0x30EE, 0x30EF}, {0x30F5, 0x30AB}, {0x30F6, 0x30B1},
      {0x31F0, 0x30AF}, {0x31F1, 0x30B7}, {0x31F2, 0x30B9}, {0x31F3, 0x30C8}, {0x31F4, 0x30CC}, {0x31F5, 0x30CF},
      {0x31F6, 0x30D2}, {0x31F7, 0x30D5}, {0x31F8, 0x30D8}, {0x31F9, 0x30DB}, {0x31FA, 0x30E0}, {0x31FB, 0x30E9},
      {0x31FC, 0x30EA}, {0x31FD, 0x30EB}, {0x31FE, 0x30EC}, {0x31FF, 0x30ED}, {0xFF67, 0xFF71}, {0xFF68, 0xFF72},
      {0xFF69, 0xFF73}, {0xFF6A, 0xFF74}, {0xFF6B, 0xFF75}, {0xFF6C, 0xFF94}, {0xFF6D, 0xFF95}, {0xFF6E, 0xFF96},
      {0xFF6F, 0xFF82}, {0x1B132, 0x3053}, {0x1B150, 0x3090}, {0x1B151, 0x3091}, {0x1B152, 0x3092},
      {0x1B155, 0x30B3}, {0x1B164, 0x30F0}, {0x1B165, 0x30F1}, {0x1B166, 0x30F2}, {0x1B167, 0x30F3}};
  StringBuilder out;
  out.reserve(s.length());
  StringView v = s.view();
  for (size_t i = 0; i < v.size();) {
    uint32_t cp = decodeUtf16(v, i);
    out.appendCodePoint(lookupMapping(kSmallKana, std::size(kSmallKana), cp));
  }
  return out.releaseString();
}

void installCaseMappers() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  String (*lower)(const String&) = &toLower;
  String (*upper)(const String&) = &toUpper;
  setUnicodeCaseMappers(lower, upper);
}

}  // namespace web::unicode
