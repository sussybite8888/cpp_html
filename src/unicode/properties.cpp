#include "unicode/properties.h"

#include <algorithm>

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

namespace {
const SpecialCaseEntry* specialCase(uint32_t cp) {
  auto it = std::lower_bound(kSpecialCasing, kSpecialCasing + kSpecialCaseCount, cp,
                             [](const SpecialCaseEntry& e, uint32_t c) { return e.cp < c; });
  return (it != kSpecialCasing + kSpecialCaseCount && it->cp == cp) ? it : nullptr;
}

String mapCase(const String& s, bool upper) {
  StringBuilder out;
  out.reserve(s.length());
  StringView v = s.view();
  for (size_t i = 0; i < v.size();) {
    uint32_t cp = decodeUtf16(v, i);
    if (const SpecialCaseEntry* sc = specialCase(cp)) {
      const uint32_t* m = upper ? sc->upper : sc->lower;
      bool any = false;
      for (int k = 0; k < 3 && m[k]; ++k) {
        out.appendCodePoint(m[k]);
        any = true;
      }
      if (any) continue;
    }
    // Final sigma: Greek capital sigma lowercases to final form at word end.
    if (!upper && cp == 0x03A3) {
      size_t j = i;
      bool atEnd = j >= v.size() || !isLetter(decodeUtf16(v, j));
      out.appendCodePoint(atEnd ? 0x03C2 : 0x03C3);
      continue;
    }
    out.appendCodePoint(upper ? toUpperSimple(cp) : toLowerSimple(cp));
  }
  return out.releaseString();
}
}  // namespace

String toLower(const String& s) { return mapCase(s, false); }
String toUpper(const String& s) { return mapCase(s, true); }

// Word-level capitalization and width transforms are part of the unicode
// text-transform package; stubs keep the input.
String toTitleCaseWords(const String& s) {
  StringBuilder out;
  StringView v = s.view();
  bool startOfWord = true;
  for (size_t i = 0; i < v.size();) {
    uint32_t cp = decodeUtf16(v, i);
    bool letterOrNumber = isLetter(cp) || isNumber(cp) || isMark(cp);
    if (startOfWord && isLetter(cp)) {
      out.appendCodePoint(toTitleSimple(cp));
      startOfWord = false;
    } else {
      out.appendCodePoint(cp);
      if (!letterOrNumber && cp != '\'' && cp != 0x2019) startOfWord = true;
      else startOfWord = false;
    }
  }
  return out.releaseString();
}
String toFullWidth(const String& s) { return s; }
String toFullSizeKana(const String& s) { return s; }

void installCaseMappers() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  setUnicodeCaseMappers(&toLower, &toUpper);
}

}  // namespace web::unicode
