// Unicode character properties (UCD 18.0, tables generated at build time
// from third_party/unicode by tools/gen/gen_unicode.py).
//
// All functions take a code point (not a code unit) and are O(1) two-stage
// table lookups. Unassigned code points return the defaults the UCD
// specifies (Cn, bidi L/R/AL by block, lb XX, ...).
#pragma once

#include <cstdint>

#include "base/string.h"
#include "generated/unicode/ucd_tables.h"

namespace web::unicode {

inline GeneralCategory generalCategory(uint32_t cp) { return static_cast<GeneralCategory>(ucdRecord(cp).generalCategory); }
inline BidiClass bidiClass(uint32_t cp) { return static_cast<BidiClass>(ucdRecord(cp).bidiClass); }
inline LineBreakClass lineBreakClass(uint32_t cp) { return static_cast<LineBreakClass>(ucdRecord(cp).lineBreak); }
inline EastAsianWidth eastAsianWidth(uint32_t cp) { return static_cast<EastAsianWidth>(ucdRecord(cp).eastAsianWidth); }
inline Script script(uint32_t cp) { return static_cast<Script>(ucdRecord(cp).script); }
inline GraphemeBreak graphemeBreak(uint32_t cp) { return static_cast<GraphemeBreak>(ucdRecord(cp).graphemeBreak); }
inline WordBreak wordBreak(uint32_t cp) { return static_cast<WordBreak>(ucdRecord(cp).wordBreak); }
inline SentenceBreak sentenceBreak(uint32_t cp) { return static_cast<SentenceBreak>(ucdRecord(cp).sentenceBreak); }
inline uint8_t combiningClass(uint32_t cp) { return ucdRecord(cp).combiningClass; }
inline bool hasFlag(uint32_t cp, UcdFlag f) { return (ucdRecord(cp).flags & f) != 0; }

inline bool isWhiteSpace(uint32_t cp) { return hasFlag(cp, kFlagWhiteSpace); }
inline bool isDefaultIgnorable(uint32_t cp) { return hasFlag(cp, kFlagDefaultIgnorable); }
inline bool isExtendedPictographic(uint32_t cp) { return hasFlag(cp, kFlagExtendedPictographic); }
inline bool isEmojiPresentation(uint32_t cp) { return hasFlag(cp, kFlagEmojiPresentation); }
inline bool isEmojiModifier(uint32_t cp) { return hasFlag(cp, kFlagEmojiModifier); }
inline bool isEmojiModifierBase(uint32_t cp) { return hasFlag(cp, kFlagEmojiModifierBase); }
inline bool isEmoji(uint32_t cp) { return hasFlag(cp, kFlagEmoji); }
inline bool isBidiMirrored(uint32_t cp) { return hasFlag(cp, kFlagBidiMirrored); }
inline bool isJoinControl(uint32_t cp) { return hasFlag(cp, kFlagJoinControl); }
inline bool isVariationSelector(uint32_t cp) { return hasFlag(cp, kFlagVariationSelector); }
inline bool isAlphabetic(uint32_t cp) { return hasFlag(cp, kFlagAlphabetic); }
inline bool isIdeographic(uint32_t cp) { return hasFlag(cp, kFlagIdeographicProp); }
inline bool isNoncharacter(uint32_t cp) { return hasFlag(cp, kFlagNoncharacterCodePoint); }

inline bool isLetter(uint32_t cp) {
  auto gc = generalCategory(cp);
  return gc >= GeneralCategory::Lu && gc <= GeneralCategory::Lo;
}
inline bool isMark(uint32_t cp) {
  auto gc = generalCategory(cp);
  return gc >= GeneralCategory::Mn && gc <= GeneralCategory::Me;
}
inline bool isNumber(uint32_t cp) {
  auto gc = generalCategory(cp);
  return gc >= GeneralCategory::Nd && gc <= GeneralCategory::No;
}
inline bool isPunctuation(uint32_t cp) {
  auto gc = generalCategory(cp);
  return gc >= GeneralCategory::Pc && gc <= GeneralCategory::Po;
}
inline bool isSymbol(uint32_t cp) {
  auto gc = generalCategory(cp);
  return gc >= GeneralCategory::Sm && gc <= GeneralCategory::So;
}
inline bool isSeparator(uint32_t cp) {
  auto gc = generalCategory(cp);
  return gc >= GeneralCategory::Zs && gc <= GeneralCategory::Zp;
}
inline bool isControl(uint32_t cp) { return generalCategory(cp) == GeneralCategory::Cc; }
inline bool isFormat(uint32_t cp) { return generalCategory(cp) == GeneralCategory::Cf; }
inline bool isAssigned(uint32_t cp) { return generalCategory(cp) != GeneralCategory::Cn; }
inline bool isUpper(uint32_t cp) { return generalCategory(cp) == GeneralCategory::Lu; }
inline bool isLower(uint32_t cp) { return generalCategory(cp) == GeneralCategory::Ll; }
// East Asian Width F or W (used for text-orientation, ruby, fallback metrics).
inline bool isWide(uint32_t cp) {
  auto w = eastAsianWidth(cp);
  return w == EastAsianWidth::F || w == EastAsianWidth::W;
}
// Scripts the shaper treats as right-to-left (Hebrew, Arabic, Syriac, Thaana, NKo, ...).
bool isRtlScript(Script s);
// Scripts that need complex shaping (Arabic, Indic, Thai, Khmer, Myanmar, ...).
bool isComplexScript(Script s);

// Simple (1:1) case mappings; return cp itself when no mapping exists.
uint32_t toLowerSimple(uint32_t cp);
uint32_t toUpperSimple(uint32_t cp);
uint32_t toTitleSimple(uint32_t cp);
uint32_t caseFold(uint32_t cp);  // CaseFolding.txt C+S
uint32_t bidiMirror(uint32_t cp);  // BidiMirroring.txt, or cp itself
// Bracket pairing for UAX #9 BD16; returns 0 when cp is not a bracket.
uint32_t bidiPairedBracket(uint32_t cp, bool& isOpen);

// Full case mapping with SpecialCasing (unconditional mappings) and the
// locale-independent rules; used by text-transform and String::toLowerUnicode.
String toLower(const String& s);
String toUpper(const String& s);
// Language-sensitive variants: `lang` is a BCP 47 tag (only the primary subtag matters). tr / az get dotted and
// dotless i; lt keeps the dot above in lowercase i and removes it after soft-dotted letters in upper / titlecase.
String toLower(const String& s, StringView lang);
String toUpper(const String& s, StringView lang);
// text-transform: capitalize (first letter of each word per CSS Text 3 §2.1.1,
// typographic letter units), full-width, full-size-kana.
String toTitleCaseWords(const String& s);
String toTitleCaseWords(const String& s, StringView lang);
String toFullWidth(const String& s);
String toFullSizeKana(const String& s);

// Installs String::toLowerUnicode/toUpperUnicode hooks. Called once by the
// module initialiser; idempotent.
void installCaseMappers();

}  // namespace web::unicode
