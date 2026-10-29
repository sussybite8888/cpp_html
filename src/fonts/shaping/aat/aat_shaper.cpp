// Owner: shaping-aat. shapeWithAAT: the HarfBuzz shaping pipeline for the AAT
// path, from code points to positioned glyphs.
//
// Pipeline (hb-ot-shape.cc hb_ot_shape_internal): Unicode properties and
// grapheme clusters, native direction, mirroring / vertical forms,
// normalization against the font's cmap (hb-ot-shape-normalize.cc), glyph
// classes, `morx`, default advances, `kerx` / `kern`, `trak`, mark zeroing,
// zero-width default ignorables, attachment offsets, deleted-glyph removal and
// default-ignorable hiding, cluster-wide glyph flags.
#include <algorithm>
#include <cmath>

#include "base/utf.h"
#include "fonts/font.h"
#include "fonts/shaping/aat/aat_internal.h"
#include "fonts/shaping/aat/aat_shaper.h"
#include "fonts/shaping/ot_layout.h"
#include "fonts/shaping/ot_shape.h"
#include "unicode/normalize.h"
#include "unicode/properties.h"

namespace web::fonts {

namespace {

using unicode::GeneralCategory;
using unicode::Script;
using namespace aat;

constexpr uint32_t tagOf(const char (&t)[5]) { return makeTag(t[0], t[1], t[2], t[3]); }

// --- Unicode properties (hb-unicode.hh, hb-ot-layout.hh) ---------------------------

// HarfBuzz's Default_Ignorable list: Unicode's, minus U+115F, U+1160, U+3164,
// U+FFA0 and U+1BCA0..1BCA3, which fonts render as spacing glyphs.
bool isDefaultIgnorable(uint32_t c) {
  if (c < 0x10000) {
    switch (c >> 8) {
      case 0x00: return c == 0x00AD;
      case 0x03: return c == 0x034F;
      case 0x06: return c == 0x061C;
      case 0x17: return c >= 0x17B4 && c <= 0x17B5;
      case 0x18: return c >= 0x180B && c <= 0x180F;
      case 0x20: return (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F);
      case 0xFE: return (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF;
      case 0xFF: return c >= 0xFFF0 && c <= 0xFFF8;
      default: return false;
    }
  }
  return (c >= 0x1D173 && c <= 0x1D17A) || (c >= 0xE0000 && c <= 0xE0FFF);
}

bool isVariationSelector(uint32_t c) { return (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0100 && c <= 0xE01EF); }

// HarfBuzz's modified combining classes: Hebrew, Arabic, Syriac, Telugu, Thai,
// Lao and Tibetan classes reordered so mark sorting gives the order fonts expect.
uint8_t modifiedCombiningClass(uint32_t c) {
  if (c == 0x1A60 || c == 0x0FC6) return 254;
  if (c == 0x0F39) return 127;
  // Classes 10..36 (Hebrew points, Arabic harakat, Syriac superscript alaph).
  static constexpr uint8_t kHebrewArabic[27] = {22, 15, 16, 17, 23, 18, 19, 20, 21, 14, 24, 12, 25, 13,
                                                10, 11, 26, 28, 29, 30, 31, 32, 33, 27, 34, 35, 36};
  uint8_t ccc = unicode::combiningClass(c);
  if (ccc >= 10 && ccc <= 36) return kHebrewArabic[ccc - 10];
  switch (ccc) {
    case 84: return 4;
    case 91: return 5;
    case 103: return 3;
    case 130: return 132;
    case 132: return 131;
    default: return ccc;
  }
}

bool isMarkCategory(uint8_t gc) {
  auto g = static_cast<GeneralCategory>(gc);
  return g == GeneralCategory::Mn || g == GeneralCategory::Mc || g == GeneralCategory::Me;
}

// _hb_glyph_info_set_unicode_props.
void setUnicodeProps(GlyphInfo& g, bool& hasCgj) {
  uint32_t u = g.codepoint;
  g.generalCategory = static_cast<uint8_t>(unicode::generalCategory(u));
  g.flags = 0;
  g.combiningClass = 0;
  if (u < 0x80) return;
  if (isDefaultIgnorable(u)) {
    g.flags |= kIgnorable;
    if (u == 0x200C) g.flags |= kZwnj;
    else if (u == 0x200D) g.flags |= kZwj;
    else if ((u >= 0x180B && u <= 0x180D) || u == 0x180F || (u >= 0xE0020 && u <= 0xE007F)) g.flags |= kHidden;
    else if (u == 0x034F) {
      hasCgj = true;
      g.flags |= kHidden;
    }
  }
  if (isMarkCategory(g.generalCategory)) {
    g.flags |= kContinuation;
    g.combiningClass = modifiedCombiningClass(u);
  }
}

bool isRegionalIndicator(uint32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }

// hb_set_unicode_props: marks, emoji modifiers, regional indicator pairs,
// ZWJ (+ Extended_Pictographic) and Other_Grapheme_Extend continue graphemes.
void setUnicodeProps(Buffer& b, uint32_t globalMask, bool& hasCgj) {
  std::vector<GlyphInfo>& info = b.info;
  for (size_t i = 0; i < info.size(); ++i) {
    info[i].mask = globalMask;
    setUnicodeProps(info[i], hasCgj);
    uint32_t u = info[i].codepoint;
    if (u < 0x80) continue;
    auto gc = static_cast<GeneralCategory>(info[i].generalCategory);
    if (gc == GeneralCategory::Ll || gc == GeneralCategory::Lu || gc == GeneralCategory::Lt ||
        gc == GeneralCategory::Lo || gc == GeneralCategory::Zs)
      continue;
    if (gc == GeneralCategory::Sk && u >= 0x1F3FB && u <= 0x1F3FF) {
      info[i].flags |= kContinuation;
    } else if (i && isRegionalIndicator(u)) {
      if (isRegionalIndicator(info[i - 1].codepoint) && !(info[i - 1].flags & kContinuation)) info[i].flags |= kContinuation;
    } else if (info[i].flags & kZwj) {
      info[i].flags |= kContinuation;
      if (i + 1 < info.size() && unicode::isExtendedPictographic(info[i + 1].codepoint)) {
        ++i;
        info[i].mask = globalMask;
        setUnicodeProps(info[i], hasCgj);
        info[i].flags |= kContinuation;
      }
    } else if ((u >= 0xFF9E && u <= 0xFF9F) || (u >= 0xE0020 && u <= 0xE007F)) {
      info[i].flags |= kContinuation;
    }
  }
}

// hb_form_clusters: one cluster per grapheme (MONOTONE_GRAPHEMES).
void formClusters(Buffer& b) {
  unsigned start = 0;
  for (unsigned i = 1; i <= b.len(); ++i) {
    if (i == b.len() || !(b.info[i].flags & kContinuation)) {
      b.mergeClusters(start, i);
      start = i;
    }
  }
}

// hb_script_get_horizontal_direction: right to left, invalid (no native
// direction: Old Hungarian, Old Italic, Runic, Tifinagh) or left to right.
enum class NativeDirection { Ltr, Rtl, Invalid };
bool hbRtlScript(Script s);
NativeDirection nativeDirection(Script s) {
  if (hbRtlScript(s)) return NativeDirection::Rtl;
  if (s == Script::Old_Hungarian || s == Script::Old_Italic || s == Script::Runic || s == Script::Tifinagh)
    return NativeDirection::Invalid;
  return NativeDirection::Ltr;
}

bool hbRtlScript(Script s) {
  switch (s) {
    case Script::Arabic: case Script::Hebrew: case Script::Syriac: case Script::Thaana: case Script::Cypriot:
    case Script::Kharoshthi: case Script::Phoenician: case Script::Nko: case Script::Lydian: case Script::Avestan:
    case Script::Imperial_Aramaic: case Script::Inscriptional_Pahlavi: case Script::Inscriptional_Parthian:
    case Script::Old_South_Arabian: case Script::Old_Turkic: case Script::Samaritan: case Script::Mandaic:
    case Script::Meroitic_Cursive: case Script::Meroitic_Hieroglyphs: case Script::Manichaean:
    case Script::Mende_Kikakui: case Script::Nabataean: case Script::Old_North_Arabian: case Script::Palmyrene:
    case Script::Psalter_Pahlavi: case Script::Hatran: case Script::Adlam: case Script::Hanifi_Rohingya:
    case Script::Old_Sogdian: case Script::Sogdian: case Script::Elymaic: case Script::Chorasmian: case Script::Yezidi:
    case Script::Old_Uyghur: case Script::Garay: case Script::Sidetic:
      return true;
    default:
      return false;
  }
}

// --- Script tags and shaper categories (hb-ot-tag.cc, hb-ot-shaper.hh) ----------------

enum class ShaperKind { Default, Arabic, Hebrew, Thai, Hangul, Indic, Khmer, Myanmar, Use };

// Lowercase ISO 15924 OpenType tags of the scripts whose shaper choice depends
// on the GSUB script found (Indic, Myanmar, USE and Syriac).
struct ScriptTag {
  Script script;
  char tag[5];
};
constexpr ScriptTag kScriptTags[] = {
    {Script::Syriac, "syrc"}, {Script::Tibetan, "tibt"}, {Script::Mongolian, "mong"}, {Script::Sinhala, "sinh"},
    {Script::Buhid, "buhd"}, {Script::Hanunoo, "hano"}, {Script::Tagalog, "tglg"}, {Script::Tagbanwa, "tagb"},
    {Script::Limbu, "limb"}, {Script::Tai_Le, "tale"}, {Script::Buginese, "bugi"}, {Script::Kharoshthi, "khar"},
    {Script::Syloti_Nagri, "sylo"}, {Script::Tifinagh, "tfng"}, {Script::Balinese, "bali"}, {Script::Nko, "nko "},
    {Script::Phags_Pa, "phag"}, {Script::Cham, "cham"}, {Script::Kayah_Li, "kali"}, {Script::Lepcha, "lepc"},
    {Script::Rejang, "rjng"}, {Script::Saurashtra, "saur"}, {Script::Sundanese, "sund"},
    {Script::Egyptian_Hieroglyphs, "egyp"}, {Script::Javanese, "java"}, {Script::Kaithi, "kthi"},
    {Script::Meetei_Mayek, "mtei"}, {Script::Tai_Tham, "lana"}, {Script::Tai_Viet, "tavt"}, {Script::Batak, "batk"},
    {Script::Brahmi, "brah"}, {Script::Mandaic, "mand"}, {Script::Chakma, "cakm"}, {Script::Miao, "plrd"},
    {Script::Sharada, "shrd"}, {Script::Takri, "takr"}, {Script::Duployan, "dupl"}, {Script::Grantha, "gran"},
    {Script::Khojki, "khoj"}, {Script::Khudawadi, "sind"}, {Script::Mahajani, "mahj"}, {Script::Manichaean, "mani"},
    {Script::Modi, "modi"}, {Script::Pahawh_Hmong, "hmng"}, {Script::Psalter_Pahlavi, "phlp"},
    {Script::Siddham, "sidd"}, {Script::Tirhuta, "tirh"}, {Script::Ahom, "ahom"}, {Script::Multani, "mult"},
    {Script::Adlam, "adlm"}, {Script::Bhaiksuki, "bhks"}, {Script::Marchen, "marc"}, {Script::Newa, "newa"},
    {Script::Masaram_Gondi, "gonm"}, {Script::Soyombo, "soyo"}, {Script::Zanabazar_Square, "zanb"},
    {Script::Dogra, "dogr"}, {Script::Gunjala_Gondi, "gong"}, {Script::Hanifi_Rohingya, "rohg"},
    {Script::Makasar, "maka"}, {Script::Medefaidrin, "medf"}, {Script::Old_Sogdian, "sogo"}, {Script::Sogdian, "sogd"},
    {Script::Elymaic, "elym"}, {Script::Nandinagari, "nand"}, {Script::Nyiakeng_Puachue_Hmong, "hmnp"},
    {Script::Wancho, "wcho"}, {Script::Chorasmian, "chrs"}, {Script::Dives_Akuru, "diak"},
    {Script::Khitan_Small_Script, "kits"}, {Script::Yezidi, "yezi"}, {Script::Cypro_Minoan, "cpmn"},
    {Script::Old_Uyghur, "ougr"}, {Script::Tangsa, "tnsa"}, {Script::Toto, "toto"}, {Script::Vithkuqi, "vith"},
    {Script::Kawi, "kawi"}, {Script::Nag_Mundari, "nagm"}, {Script::Garay, "gara"}, {Script::Gurung_Khema, "gukh"},
    {Script::Kirat_Rai, "krai"}, {Script::Ol_Onal, "onao"}, {Script::Sunuwar, "sunu"}, {Script::Todhri, "todr"},
    {Script::Tulu_Tigalari, "tutg"}, {Script::Beria_Erfe, "berf"}, {Script::Sidetic, "sidt"},
    {Script::Tai_Yo, "tayo"}, {Script::Tolong_Siki, "tols"}, {Script::Jurchen, "jurc"},
    {Script::Proto_Cuneiform, "pcun"}, {Script::Seal, "seal"},
};

// Indic scripts: (old tag, new-tag stem) — 'deva' / 'dev2' / 'dev3'.
struct IndicTag {
  Script script;
  char old[5], stem[4];
};
constexpr IndicTag kIndicTags[] = {
    {Script::Devanagari, "deva", "dev"}, {Script::Bengali, "beng", "bng"}, {Script::Gurmukhi, "guru", "gur"},
    {Script::Gujarati, "gujr", "gjr"},   {Script::Oriya, "orya", "ory"},   {Script::Tamil, "taml", "tml"},
    {Script::Telugu, "telu", "tel"},     {Script::Kannada, "knda", "knd"}, {Script::Malayalam, "mlym", "mlm"},
};

std::vector<uint32_t> scriptTagsFor(Script s) {
  for (const IndicTag& t : kIndicTags)
    if (t.script == s)
      return {makeTag(t.stem[0], t.stem[1], t.stem[2], '3'), makeTag(t.stem[0], t.stem[1], t.stem[2], '2'), tagOf(t.old)};
  if (s == Script::Myanmar) return {tagOf("mym2"), tagOf("mymr")};
  for (const ScriptTag& t : kScriptTags)
    if (t.script == s) return {tagOf(t.tag)};
  return {};
}

// Offset of the script table for `tag` in a GSUB/GPOS ScriptList, 0 if none.
size_t findScript(Blob table, uint32_t tag) {
  size_t list = table.u16(4);
  if (!list) return 0;
  unsigned count = table.u16(list);
  for (unsigned i = 0; i < count; ++i) {
    size_t rec = list + 2 + static_cast<size_t>(i) * 6;
    if (!table.has(rec, 6)) break;
    if (table.u32(rec) == tag) return list + table.u16(rec + 4);
  }
  return 0;
}

// hb_ot_layout_table_select_script: the script's tags, then DFLT, dflt, latn.
uint32_t chosenScript(Blob table, Script s) {
  if (table.u16(0) != 1) return 0;
  for (uint32_t t : scriptTagsFor(s))
    if (findScript(table, t)) return t;
  for (uint32_t t : {tagOf("DFLT"), tagOf("dflt"), tagOf("latn")})
    if (findScript(table, t)) return t;
  return 0;
}

// hb_ot_shaper_categorize.
ShaperKind categorize(Script s, bool horizontal, uint32_t gsubScript) {
  const uint32_t dflt = tagOf("DFLT"), latn = tagOf("latn");
  switch (s) {
    case Script::Arabic: return horizontal ? ShaperKind::Arabic : ShaperKind::Default;
    case Script::Syriac: return gsubScript != dflt && horizontal ? ShaperKind::Arabic : ShaperKind::Default;
    case Script::Thai: case Script::Lao: return ShaperKind::Thai;
    case Script::Hangul: return ShaperKind::Hangul;
    case Script::Hebrew: return ShaperKind::Hebrew;
    case Script::Khmer: return ShaperKind::Khmer;
    case Script::Myanmar:
      return gsubScript == dflt || gsubScript == latn || gsubScript == tagOf("mymr") ? ShaperKind::Default
                                                                                       : ShaperKind::Myanmar;
    default: break;
  }
  for (const IndicTag& t : kIndicTags)
    if (t.script == s) {
      if (gsubScript == dflt || gsubScript == latn) return ShaperKind::Default;
      return (gsubScript & 0xFF) == '3' ? ShaperKind::Use : ShaperKind::Indic;
    }
  for (const ScriptTag& t : kScriptTags)
    if (t.script == s && s != Script::Syriac)
      return gsubScript == dflt || gsubScript == latn ? ShaperKind::Default : ShaperKind::Use;
  return ShaperKind::Default;
}

// Shaper traits: zero_width_marks != NONE, fallback_position.
bool scriptZeroMarks(ShaperKind k) {
  return k != ShaperKind::Hangul && k != ShaperKind::Indic && k != ShaperKind::Khmer;
}
bool scriptFallbackPosition(ShaperKind k) {
  return k == ShaperKind::Default || k == ShaperKind::Arabic || k == ShaperKind::Hebrew || k == ShaperKind::Hangul;
}

// Whether the GPOS script/default language system of the run has `feature`.
bool gposHasFeature(Blob gpos, Script s, uint32_t feature) {
  uint32_t chosen = chosenScript(gpos, s);
  if (!chosen) return false;
  size_t script = findScript(gpos, chosen);
  size_t langSys = gpos.u16(script) ? script + gpos.u16(script) : 0;
  if (!langSys) return false;
  size_t featureList = gpos.u16(6);
  auto tagAt = [&](unsigned index) { return gpos.u32(featureList + 2 + static_cast<size_t>(index) * 6); };
  unsigned required = gpos.u16(langSys + 2);
  if (required != 0xFFFF && required < gpos.u16(featureList) && tagAt(required) == feature) return true;
  unsigned count = gpos.u16(langSys + 4);
  for (unsigned i = 0; i < count; ++i) {
    unsigned index = gpos.u16(langSys + 6 + static_cast<size_t>(i) * 2);
    if (index < gpos.u16(featureList) && tagAt(index) == feature) return true;
  }
  return false;
}

bool hasData(ByteSpan t) { return Blob(t).u32(0) != 0; }

// --- Font access ---------------------------------------------------------------------------

struct FontAccess {
  const Font& font;
  const FontData& data;
  unsigned numGlyphs;
  bool glyph(uint32_t cp, uint32_t& g) const {
    g = data.glyphForCodePoint(cp);
    return g != kMissingGlyph;
  }
};

// --- Normalization (hb-ot-shape-normalize.cc, COMPOSED_DIACRITICS mode) -------------------

// One canonical decomposition step ab -> (a, b), derived from the full
// decomposition: b is its last character, a the composition of the rest.
bool decomposeStep(uint32_t ab, uint32_t& a, uint32_t& b) {
  std::u16string full;
  unicode::decompose(ab, false, full);
  std::vector<uint32_t> cps;
  for (size_t i = 0; i < full.size();) cps.push_back(decodeUtf16(full, i));
  if (cps.empty() || (cps.size() == 1 && cps[0] == ab)) return false;
  if (cps.size() == 1) {
    a = cps[0];
    b = 0;
    return true;
  }
  b = cps.back();
  a = cps[0];
  for (size_t i = 1; i + 1 < cps.size(); ++i) {
    uint32_t c = unicode::composePair(a, cps[i]);
    if (!c) return false;
    a = c;
  }
  return true;
}

enum SpaceType : uint8_t {
  kNotSpace = 0, kSpaceEm = 1, kSpaceEm2 = 2, kSpaceEm3 = 3, kSpaceEm4 = 4, kSpaceEm5 = 5, kSpaceEm6 = 6,
  kSpaceEm16 = 16, kSpace4Em18 = 17, kSpace = 18, kSpaceFigure = 19, kSpacePunctuation = 20, kSpaceNarrow = 21,
};

uint8_t spaceFallbackType(uint32_t u) {
  switch (u) {
    case 0x0020: case 0x00A0: return kSpace;
    case 0x2000: case 0x2002: return kSpaceEm2;
    case 0x2001: case 0x2003: case 0x3000: return kSpaceEm;
    case 0x2004: return kSpaceEm3;
    case 0x2005: return kSpaceEm4;
    case 0x2006: return kSpaceEm6;
    case 0x2007: return kSpaceFigure;
    case 0x2008: return kSpacePunctuation;
    case 0x2009: return kSpaceEm5;
    case 0x200A: return kSpaceEm16;
    case 0x202F: return kSpaceNarrow;
    case 0x205F: return kSpace4Em18;
    default: return kNotSpace;
  }
}

struct Normalizer {
  Buffer& b;
  const FontAccess& f;
  bool hasCgj = false;

  void nextChar(uint32_t glyph) {
    b.cur().glyphIndex = glyph;
    b.nextGlyph();
  }
  void outputChar(uint32_t u, uint32_t glyph) {
    b.cur().glyphIndex = glyph;
    b.outputGlyph(u);
    setUnicodeProps(b.prev(), hasCgj);
  }
  unsigned decompose(bool shortest, uint32_t ab, int depth = 0) {
    uint32_t a = 0, c = 0, aGlyph = 0, cGlyph = 0;
    if (depth > 8 || !decomposeStep(ab, a, c) || (c && !f.glyph(c, cGlyph))) return 0;
    bool hasA = f.glyph(a, aGlyph);
    if (shortest && hasA) {
      outputChar(a, aGlyph);
      if (c) outputChar(c, cGlyph);
      return c ? 2 : 1;
    }
    if (unsigned ret = decompose(shortest, a, depth + 1)) {
      if (c) outputChar(c, cGlyph);
      return ret + (c ? 1 : 0);
    }
    if (hasA) {
      outputChar(a, aGlyph);
      if (c) outputChar(c, cGlyph);
      return c ? 2 : 1;
    }
    return 0;
  }
  void decomposeCurrent(bool shortest) {
    uint32_t u = b.cur().codepoint, glyph = 0;
    if (shortest && f.glyph(u, glyph)) return nextChar(glyph);
    if (decompose(shortest, u)) return b.skipGlyph();
    if (!shortest && f.glyph(u, glyph)) return nextChar(glyph);
    if (static_cast<GeneralCategory>(b.cur().generalCategory) == GeneralCategory::Zs) {
      uint8_t type = spaceFallbackType(u);
      uint32_t space = 0;
      if (type != kNotSpace && f.glyph(0x20, space)) {
        b.cur().spaceType = type;
        return nextChar(space);
      }
    }
    if (u == 0x2011) {  // NON-BREAKING HYPHEN falls back to HYPHEN
      uint32_t other = 0;
      if (f.glyph(0x2010, other)) return nextChar(other);
    }
    nextChar(glyph);
  }
  void variationSelectorCluster(unsigned end) {
    // HarfBuzz gives up on normalizing clusters with variation selectors.
    while (b.idx + 1 < end && b.successful) {
      if (isVariationSelector(b.info[b.idx + 1].codepoint)) {
        uint32_t base = b.cur().codepoint;
        uint32_t g = f.data.glyphForCodePointWithVariation(base, b.info[b.idx + 1].codepoint);
        if (g != kMissingGlyph) {
          b.cur().glyphIndex = g;
          b.replaceGlyphs(2, 1, &base);
        } else {
          uint32_t g0 = 0;
          f.glyph(base, g0);
          nextChar(g0);
          b.cur().flags |= kVariationSelector;
          f.glyph(b.cur().codepoint, g0);
          nextChar(g0);
        }
        while (b.idx < end && b.successful && isVariationSelector(b.cur().codepoint)) {
          uint32_t g1 = 0;
          f.glyph(b.cur().codepoint, g1);
          nextChar(g1);
        }
      } else {
        uint32_t g = 0;
        f.glyph(b.cur().codepoint, g);
        nextChar(g);
      }
    }
    if (b.idx < end) {
      uint32_t g = 0;
      f.glyph(b.cur().codepoint, g);
      nextChar(g);
    }
  }
  void run() {
    if (b.info.empty()) return;
    unsigned count = b.len();
    bool allSimple = true;
    // Round 1: decompose. Runs without marks keep the font's glyphs; a base
    // followed by marks is decomposed fully so it can recompose below.
    b.clearOutput();
    b.idx = 0;
    do {
      unsigned end = b.idx + 1;
      while (end < count && !isMarkCategory(b.info[end].generalCategory)) ++end;
      if (end < count) --end;  // leave one base for the marks to cluster with
      while (b.idx < end && b.successful) decomposeCurrent(true);
      if (b.idx >= count || !b.successful) break;
      allSimple = false;
      end = b.idx + 1;
      while (end < count && isMarkCategory(b.info[end].generalCategory)) ++end;
      bool hasVs = false;
      for (unsigned i = b.idx; i < end; ++i) hasVs |= isVariationSelector(b.info[i].codepoint);
      if (hasVs) variationSelectorCluster(end);
      else
        while (b.idx < end && b.successful) decomposeCurrent(false);
    } while (b.idx < count && b.successful);
    b.sync();
    if (allSimple) return;
    // Round 2: reorder marks by modified combining class (short sequences only).
    for (unsigned i = 0; i < b.len(); ++i) {
      if (!b.info[i].combiningClass) continue;
      unsigned end = i + 1;
      while (end < b.len() && b.info[end].combiningClass) ++end;
      if (end - i <= 32)
        b.sort(i, end, [](const GlyphInfo& x, const GlyphInfo& y) {
          return x.combiningClass < y.combiningClass ? -1 : x.combiningClass == y.combiningClass ? 0 : 1;
        });
      i = end;
    }
    // A CGJ that did not block any reordering becomes skippable.
    if (hasCgj)
      for (unsigned i = 1; i + 1 < b.len(); ++i)
        if (b.info[i].codepoint == 0x034F &&
            (!b.info[i + 1].combiningClass || b.info[i - 1].combiningClass <= b.info[i + 1].combiningClass))
          b.info[i].flags &= ~kHidden;
    // Round 3: recompose marks with their starter when the font has the composite.
    b.clearOutput();
    count = b.len();
    unsigned starter = 0;
    b.nextGlyph();
    while (b.idx < count && b.successful) {
      uint32_t composed = 0, glyph = 0;
      if (isMarkCategory(b.cur().generalCategory) &&
          (starter == b.outLen() - 1 || b.prev().combiningClass < b.cur().combiningClass) &&
          (composed = unicode::composePair(b.out[starter].codepoint, b.cur().codepoint)) && f.glyph(composed, glyph)) {
        if (!b.nextGlyph()) break;
        b.mergeOutClusters(starter, b.outLen());
        b.out.pop_back();
        b.out[starter].codepoint = composed;
        b.out[starter].glyphIndex = glyph;
        setUnicodeProps(b.out[starter], hasCgj);
        continue;
      }
      if (!b.nextGlyph()) break;
      if (b.prev().combiningClass == 0) starter = b.outLen() - 1;
    }
    b.sync();
  }
};

// Vertical presentation forms used when the font has no `vert` (hb_ot_rotate_chars).
uint32_t verticalCharFor(uint32_t u) {
  static constexpr uint32_t kPairs[][2] = {
      {0x2013, 0xFE32}, {0x2014, 0xFE31}, {0x2025, 0xFE30}, {0x2026, 0xFE19}, {0x3001, 0xFE11}, {0x3002, 0xFE12},
      {0x3008, 0xFE3F}, {0x3009, 0xFE40}, {0x300A, 0xFE3D}, {0x300B, 0xFE3E}, {0x300C, 0xFE41}, {0x300D, 0xFE42},
      {0x300E, 0xFE43}, {0x300F, 0xFE44}, {0x3010, 0xFE3B}, {0x3011, 0xFE3C}, {0x3014, 0xFE39}, {0x3015, 0xFE3A},
      {0x3016, 0xFE17}, {0x3017, 0xFE18}, {0xFE4F, 0xFE34}, {0xFF01, 0xFE15}, {0xFF08, 0xFE35}, {0xFF09, 0xFE36},
      {0xFF0C, 0xFE10}, {0xFF1A, 0xFE13}, {0xFF1B, 0xFE14}, {0xFF1F, 0xFE16}, {0xFF3B, 0xFE47}, {0xFF3D, 0xFE48},
      {0xFF3F, 0xFE33}, {0xFF5B, 0xFE37}, {0xFF5D, 0xFE38},
  };
  for (const auto& p : kPairs)
    if (p[0] == u) return p[1];
  return u;
}

// The user feature list HarfBuzz receives: options' booleans as features,
// then the explicit features (later entries of the same tag win in OpenType;
// the AAT map keeps the earliest, as HarfBuzz).
std::vector<Feature> userFeatures(const ShapeOptions& o) {
  std::vector<Feature> f;
  if (!o.kerning) f.push_back({tagOf("kern"), 0});
  if (!o.ligatures) {
    f.push_back({tagOf("liga"), 0});
    f.push_back({tagOf("clig"), 0});
  }
  f.insert(f.end(), o.features.begin(), o.features.end());
  return f;
}

// Final value of a global feature (last setting wins), or `fallback`.
uint32_t featureValue(const std::vector<Feature>& f, uint32_t tag, uint32_t fallback) {
  for (auto it = f.rbegin(); it != f.rend(); ++it)
    if (it->tag == tag) return it->value;
  return fallback;
}

struct ShapingRun {
  Buffer b;
  aat::Plan plan;
  const ShapeOptions* options = nullptr;
  bool targetBackward = false;
  bool horizontalRun = true;
};

// Default advances (hb_ot_position_default) and space fallback widths. Synthetic bold adds nothing to the advances:
// Chrome measures Impact at weight 700 (synthesized) exactly like weight 400 (tests/probes/shaping-ot/widths).
void positionDefault(ShapingRun& r, const FontAccess& f) {
  Buffer& b = r.b;
  b.clearPositions();
  int upem = f.data.metrics().unitsPerEm;
  for (unsigned i = 0; i < b.len(); ++i) {
    uint32_t g = b.info[i].codepoint;
    bool valid = g < static_cast<uint32_t>(std::max(f.numGlyphs, 1u)) && g != kDeletedGlyph;
    if (r.horizontalRun) b.pos[i].xAdvance = valid ? static_cast<float>(f.data.advance(static_cast<GlyphId>(g))) : 0;
    else b.pos[i].yAdvance = valid ? -static_cast<float>(f.data.verticalAdvance(static_cast<GlyphId>(g))) : 0;
    uint8_t type = b.info[i].spaceType;
    if (static_cast<GeneralCategory>(b.info[i].generalCategory) != GeneralCategory::Zs || type == kNotSpace || type == kSpace)
      continue;
    float adv;
    uint32_t glyph = 0;
    if (type <= kSpaceEm16) adv = std::round(static_cast<float>(upem) / type);
    else if (type == kSpace4Em18) adv = std::floor(upem * 4.f / 18);
    else if (type == kSpaceFigure) {
      adv = b.pos[i].xAdvance;
      for (uint32_t d = '0'; d <= '9'; ++d)
        if (f.glyph(d, glyph)) {
          adv = static_cast<float>(f.data.advance(static_cast<GlyphId>(glyph)));
          break;
        }
    } else if (type == kSpacePunctuation) {
      adv = (f.glyph('.', glyph) || f.glyph(',', glyph)) ? static_cast<float>(f.data.advance(static_cast<GlyphId>(glyph)))
                                                          : b.pos[i].xAdvance;
    } else {  // narrow: half a space
      adv = std::floor(b.pos[i].xAdvance / 2);
    }
    if (r.horizontalRun) b.pos[i].xAdvance = adv;
    else b.pos[i].yAdvance = -adv;
  }
}

void zeroMarkWidths(Buffer& b, bool adjustOffsets) {
  for (unsigned i = 0; i < b.len(); ++i) {
    if (!(b.info[i].flags & kIsMark)) continue;
    GlyphPos& p = b.pos[i];
    if (adjustOffsets) {
      p.xOffset -= p.xAdvance;
      p.yOffset -= p.yAdvance;
    }
    p.xAdvance = p.yAdvance = 0;
  }
}

bool defaultIgnorable(const GlyphInfo& g) { return (g.flags & kIgnorable) != 0; }

// --- Fallback mark positioning (hb-ot-shape-fallback.cc) --------------------------------

enum : uint8_t {
  kAttachedBelowLeft = 200, kAttachedBelow = 202, kAttachedAbove = 214, kAttachedAboveRight = 216,
  kBelowLeft = 218, kBelow = 220, kBelowRight = 222, kAboveLeft = 228, kAbove = 230, kAboveRight = 232,
  kDoubleBelow = 233, kDoubleAbove = 234,
};

// recategorize_combining_class: Thai/Lao specials, then HarfBuzz's modified
// Hebrew/Arabic/Thai/Lao/Tibetan classes mapped to positional classes.
uint8_t recategorize(uint32_t u, uint8_t klass) {
  if (klass >= 200) return klass;
  if ((u & ~0xFFu) == 0x0E00) {
    if (klass == 0) {
      switch (u) {
        case 0x0E31: case 0x0E34: case 0x0E35: case 0x0E36: case 0x0E37: case 0x0E47: case 0x0E4C: case 0x0E4D:
        case 0x0E4E: klass = kAboveRight; break;
        case 0x0EB1: case 0x0EB4: case 0x0EB5: case 0x0EB6: case 0x0EB7: case 0x0EBB: case 0x0ECC: case 0x0ECD:
          klass = kAbove; break;
        case 0x0EBC: klass = kBelow; break;
        default: break;
      }
    } else if (u == 0x0E3A) {
      klass = kBelowRight;
    }
  }
  switch (klass) {
    case 22: case 15: case 16: case 17: case 23: case 18: case 19: case 20: case 21: case 24: case 25:
      return kBelow;  // Hebrew vowel points and meteg
    case 13: return kAttachedAbove;          // rafe
    case 10: return kAboveRight;             // shin dot
    case 11: case 14: return kAboveLeft;     // sin dot, holam
    case 26: return kAbove;                  // point varika
    case 28: case 29: case 31: case 32: case 27: case 34: case 35: case 36: return kAbove;  // Arabic above marks
    case 30: case 33: return kBelow;         // kasratan, kasra
    case 3: return kBelowRight;              // Thai sara u / uu
    case 107: return kAboveRight;            // Thai mai
    case 118: return kBelow;                 // Lao sign u / uu
    case 122: return kAbove;                 // Lao mai
    case 129: return kBelow;                 // Tibetan sign aa
    case 132: return kAbove;                 // Tibetan sign i
    case 131: return kBelow;                 // Tibetan sign u
    default: return klass;
  }
}

struct Extents {
  float xBearing = 0, yBearing = 0, width = 0, height = 0;  // HarfBuzz convention: height <= 0
};

Extents extentsOf(const FontAccess& f, uint32_t glyph) {
  Extents e;
  if (glyph >= f.numGlyphs || glyph == kDeletedGlyph) return e;
  gfx::Rect r = f.data.glyphBounds(static_cast<GlyphId>(glyph));  // font units, y up
  e.xBearing = r.x;
  e.yBearing = r.y + r.height;
  e.width = r.width;
  e.height = -r.height;
  return e;
}

uint8_t markClass(const GlyphInfo& g) { return isMarkCategory(g.generalCategory) ? g.combiningClass : 0; }

void positionMark(const FontAccess& f, Buffer& b, Extents& base, unsigned i, uint8_t klass) {
  Extents mark = extentsOf(f, b.info[i].codepoint);
  float yGap = static_cast<float>(f.data.metrics().unitsPerEm / 16);
  GlyphPos& pos = b.pos[i];
  pos.xOffset = pos.yOffset = 0;
  switch (klass) {
    case kDoubleBelow:
    case kDoubleAbove:
      if (!b.vertical && !b.backward) {
        pos.xOffset = base.xBearing + base.width - std::trunc(mark.width / 2) - mark.xBearing;
        break;
      }
      if (!b.vertical) {
        pos.xOffset = base.xBearing - std::trunc(mark.width / 2) - mark.xBearing;
        break;
      }
      [[fallthrough]];
    default:
      pos.xOffset = base.xBearing + std::trunc((base.width - mark.width) / 2) - mark.xBearing;
      break;
    case kAttachedBelowLeft:
    case kBelowLeft:
    case kAboveLeft:
      pos.xOffset = base.xBearing - mark.xBearing;
      break;
    case kAttachedAboveRight:
    case kBelowRight:
    case kAboveRight:
      pos.xOffset = base.xBearing + base.width - mark.width - mark.xBearing;
      break;
  }
  switch (klass) {
    case kDoubleBelow: case kBelowLeft: case kBelow: case kBelowRight:
      base.height -= yGap;
      [[fallthrough]];
    case kAttachedBelowLeft: case kAttachedBelow:
      pos.yOffset = base.yBearing + base.height - mark.yBearing;
      if ((yGap > 0) == (pos.yOffset > 0)) {  // the base has no descender: no gap needed
        base.height -= pos.yOffset;
        pos.yOffset = 0;
      }
      base.height += mark.height;
      break;
    case kDoubleAbove: case kAboveLeft: case kAbove: case kAboveRight:
      base.yBearing += yGap;
      base.height -= yGap;
      [[fallthrough]];
    case kAttachedAbove: case kAttachedAboveRight: {
      pos.yOffset = base.yBearing - mark.yBearing - mark.height;
      if ((yGap > 0) != (pos.yOffset > 0)) {
        float correction = -std::trunc(pos.yOffset / 2);
        base.yBearing += correction;
        base.height -= correction;
        pos.yOffset += correction;
      }
      base.yBearing -= mark.height;
      base.height += mark.height;
      break;
    }
    default:
      break;
  }
}

void positionAroundBase(const FontAccess& f, Buffer& b, unsigned base, unsigned end) {
  b.unsafeToBreak(base, end);
  Extents baseExtents = extentsOf(f, b.info[base].codepoint);
  baseExtents.yBearing += b.pos[base].yOffset;
  baseExtents.xBearing = 0;
  uint32_t baseGlyph = b.info[base].codepoint;
  baseExtents.width = baseGlyph < f.numGlyphs ? static_cast<float>(f.data.advance(static_cast<GlyphId>(baseGlyph))) : 0;
  float xOffset = 0, yOffset = 0;
  if (!b.backward) {
    xOffset = -b.pos[base].xAdvance;
    yOffset = -b.pos[base].yAdvance;
  }
  // AAT glyphs carry no ligature component data, so every mark attaches to
  // the whole base (HarfBuzz's num_lig_components == 1 path).
  unsigned lastClass = 255;
  Extents clusterExtents = baseExtents;
  for (unsigned i = base + 1; i < end; ++i) {
    uint8_t klass = markClass(b.info[i]);
    if (klass) {
      if (lastClass != klass) {
        lastClass = klass;
        clusterExtents = baseExtents;
      }
      positionMark(f, b, clusterExtents, i, klass);
      b.pos[i].xAdvance = b.pos[i].yAdvance = 0;
      b.pos[i].xOffset += xOffset;
      b.pos[i].yOffset += yOffset;
    } else if (!b.backward) {
      xOffset -= b.pos[i].xAdvance;
      yOffset -= b.pos[i].yAdvance;
    } else {
      xOffset += b.pos[i].xAdvance;
      yOffset += b.pos[i].yAdvance;
    }
  }
}

void positionCluster(const FontAccess& f, Buffer& b, unsigned start, unsigned end) {
  if (end - start < 2) return;
  for (unsigned i = start; i < end; ++i) {
    if (isMarkCategory(b.info[i].generalCategory)) continue;
    unsigned j = i + 1;
    for (; j < end; ++j) {
      if ((b.info[j].flags & kHidden) || defaultIgnorable(b.info[j])) continue;
      if (!isMarkCategory(b.info[j].generalCategory)) break;
    }
    positionAroundBase(f, b, i, j);
    i = j - 1;
  }
}

void fallbackMarkPosition(const FontAccess& f, Buffer& b) {
  unsigned start = 0, count = b.len();
  for (unsigned i = 1; i < count; ++i) {
    const GlyphInfo& g = b.info[i];
    if (!isMarkCategory(g.generalCategory) && !(g.flags & kHidden) && !defaultIgnorable(g)) {
      positionCluster(f, b, start, i);
      start = i;
    }
  }
  positionCluster(f, b, start, count);
}

// GPOS on morx output (hb_ot_position: map.position after the default advances; Apple Color Emoji's `mark` feature,
// AquaKana, Athelas, Cochin, Kailasa, Brush Script). The OpenType engine (ot::applyLayout) runs on an ot::Buffer built
// from the AAT buffer: glyph ids, clusters and positions (font units -> 16.16 px at the font scale), GDEF glyph
// classes of the glyphs morx produced (hb_aat_apply_context_t::replace_glyph refreshes them), and the global
// feature mask of the plan compiled for the run's script, language and features. Positions come back as the
// OpenType engine's delta in font units, so untouched glyphs stay exact integers.
// Ranged features (hb_feature_t start/end) are not applied here: ShapeOptions features (Feature{tag,value}) cannot carry
// a range, so every glyph gets the plan's global mask; the only ranged features in the engine (Han kerning trim,
// ot::hanKerningFeatures) belong to the OpenType path, which AAT fonts do not take.
void applyGposOnAat(ShapingRun& r, const FontAccess& f) {
  Buffer& b = r.b;
  if (!r.options || b.len() == 0 || Blob(f.data.gpos()).u16(0) != 1) return;
  ShapeOptions opts = *r.options;
  opts.direction = b.backward && r.horizontalRun ? gfx::TextDirection::Rtl : gfx::TextDirection::Ltr;
  std::shared_ptr<const ot::Plan> plan = ot::planFor(f.font, opts);
  const ot::Face& face = *plan->face;
  if (!face.gpos.valid()) return;
  ot::FontScale fs;
  fs.init(face, f.font);
  if (fs.xScale <= 0 || face.upem <= 0) return;
  const double fromUnits = static_cast<double>(fs.xScale) / face.upem, toUnits = 1 / fromUnits;
  ot::Buffer ob;
  ob.direction = !r.horizontalRun ? ot::Direction::Ttb : b.backward ? ot::Direction::Rtl : ot::Direction::Ltr;
  ob.script = opts.script;
  for (unsigned i = 0; i < b.len(); ++i) {
    const GlyphInfo& g = b.info[i];
    ot::GlyphInfo o;
    o.codepoint = g.codepoint;
    o.cluster = g.cluster;
    o.mask = plan->map.globalMask | (g.mask & kGlyphFlagsDefined);
    o.generalCategory = g.generalCategory;
    o.combiningClass = g.combiningClass;
    o.spaceType = g.spaceType;
    if (g.flags & kIgnorable) o.uflags |= ot::kIgnorable;
    if (g.flags & kHidden) o.uflags |= ot::kHidden;
    if (g.flags & kContinuation) o.uflags |= ot::kContinuation;
    if (g.flags & kZwj) o.uflags |= ot::kZwj;
    if (g.flags & kZwnj) o.uflags |= ot::kZwnj;
    o.glyphProps = face.gdef.hasGlyphClasses() ? face.gdef.glyphProps(g.codepoint)
                                               : static_cast<uint16_t>((g.flags & kIsMark) ? ot::kPropsMark : ot::kPropsBaseGlyph);
    ob.info.push_back(o);
    const GlyphPos& p = b.pos[i];
    ot::GlyphPos q;
    q.xAdvance = std::llround(p.xAdvance * fromUnits);
    q.yAdvance = std::llround(p.yAdvance * fromUnits);
    q.xOffset = std::llround(p.xOffset * fromUnits);
    q.yOffset = std::llround(p.yOffset * fromUnits);
    ob.pos.push_back(q);
  }
  ob.enter();
  const std::vector<ot::GlyphPos> before = ob.pos;
  ot::applyLayout(1, *plan, fs, ob);
  if (ob.len() != b.len() || ob.pos.size() != b.pos.size()) return;  // GPOS never changes the glyph count
  auto delta = [&](int64_t now, int64_t was) { return static_cast<float>(static_cast<double>(now - was) * toUnits); };
  for (unsigned i = 0; i < b.len(); ++i) {
    GlyphPos& p = b.pos[i];
    const ot::GlyphPos& q = ob.pos[i];
    p.xAdvance += delta(q.xAdvance, before[i].xAdvance);
    p.yAdvance += delta(q.yAdvance, before[i].yAdvance);
    p.xOffset += delta(q.xOffset, before[i].xOffset);
    p.yOffset += delta(q.yOffset, before[i].yOffset);
    p.attachChain = q.attachChain;
    p.attachType = q.attachType;
    b.info[i].mask |= ob.info[i].mask & kGlyphFlagsDefined;
  }
  if (ob.hasGposAttachment) b.hasAttachment = true;
}

// hb_ot_position: advances, AAT positioning, mark zeroing, attachments.
void position(ShapingRun& r, const FontAccess& f, const KernParams& kp) {
  Buffer& b = r.b;
  const aat::Plan& plan = r.plan;
  positionDefault(r, f);
  for (GlyphPos& p : b.pos) p.attachChain = 0, p.attachType = kAttachNone;
  if (plan.applyGpos && plan.applyMorx) applyGposOnAat(r, f);
  if (plan.applyKerx) applyKerx(Blob(f.data.kerx()), Blob(f.data.table(tagOf("ankr"))), b, kp);
  if (plan.applyKern) applyKern(Blob(f.data.kern()), b, kp);
  if (plan.applyTrak) applyTracking(Blob(f.data.table(tagOf("trak"))), f.font.size(), b);
  if (plan.zeroMarks && plan.defaultShaper) zeroMarkWidths(b, plan.adjustMarkOffsets && !b.backward);
  for (unsigned i = 0; i < b.len(); ++i) {
    if (!defaultIgnorable(b.info[i])) continue;
    b.pos[i].xAdvance = b.pos[i].yAdvance = 0;
    if (r.horizontalRun) b.pos[i].xOffset = 0;
    else b.pos[i].yOffset = 0;
  }
  propagateAttachments(b);
  if (plan.fallbackMarkPositioning) fallbackMarkPosition(f, b);
  if (b.backward) b.reverse();
}

// hb_ot_substitute_post: deleted glyphs, default ignorables.
void substitutePost(ShapingRun& r, const FontAccess& f) {
  Buffer& b = r.b;
  if (r.plan.applyMorx && !r.plan.applyGpos && b.hasDeleted)
    b.deleteGlyphsInplace([](const GlyphInfo& g) { return (g.flags & kAatDeleted) != 0; });
  bool anyIgnorable = std::any_of(b.info.begin(), b.info.end(), defaultIgnorable);
  if (!anyIgnorable) return;
  uint32_t space = 0;
  if (f.glyph(' ', space)) {
    for (GlyphInfo& g : b.info)
      if (defaultIgnorable(g)) g.codepoint = space;
  } else {
    b.deleteGlyphsInplace(defaultIgnorable);
  }
}

// hb_propagate_flags: every glyph of a cluster carries the cluster's flags.
void propagateFlags(Buffer& b) {
  for (unsigned start = 0; start < b.len();) {
    unsigned end = start + 1;
    while (end < b.len() && b.info[end].cluster == b.info[start].cluster) ++end;
    uint32_t mask = 0;
    for (unsigned i = start; i < end; ++i) mask |= b.info[i].mask;
    mask &= kGlyphFlagsDefined;
    for (unsigned i = start; i < end; ++i) b.info[i].mask = (b.info[i].mask & ~kGlyphFlagsDefined) | mask;
    start = end;
  }
}

bool prepareRun(ShapingRun& r, const FontAccess& f, StringView text, size_t start, size_t end, const ShapeOptions& options) {
  Buffer& b = r.b;
  r.horizontalRun = options.orientation != GlyphOrientation::VerticalUpright;
  r.targetBackward = r.horizontalRun && options.direction == gfx::TextDirection::Rtl;
  b.vertical = !r.horizontalRun;
  b.backward = r.targetBackward;
  StringView run = text.substr(0, end);
  for (size_t i = start; i < end;) {
    GlyphInfo g;
    g.cluster = static_cast<uint32_t>(i);
    g.codepoint = decodeUtf16(run, i);
    b.info.push_back(g);
  }
  b.resetLimits();
  bool hasCgj = false;
  std::vector<Feature> features = userFeatures(options);
  bool kern = r.horizontalRun ? featureValue(features, tagOf("kern"), 1) != 0 : featureValue(features, tagOf("vkrn"), 0) != 0;
  setUnicodeProps(b, kern ? kKernMask : 0, hasCgj);
  formClusters(b);
  // hb_ensure_native_direction: shape in the script's own direction (digits
  // and regional indicators alone count as left to right).
  NativeDirection native = nativeDirection(options.script);
  if (r.horizontalRun && native != NativeDirection::Invalid) {
    bool nativeRtl = native == NativeDirection::Rtl;
    if (nativeRtl && !b.backward) {
      bool letter = false, numberOrRi = false;
      for (const GlyphInfo& g : b.info) {
        uint32_t u = g.codepoint;
        if (unicode::isLetter(u)) letter = true;
        else if (unicode::generalCategory(u) == GeneralCategory::Nd || isRegionalIndicator(u)) numberOrRi = true;
      }
      if (numberOrRi && !letter) nativeRtl = false;
    }
    if (nativeRtl != b.backward) {
      b.reverseGraphemes();
      b.backward = !b.backward;
    }
  }
  // hb_ot_rotate_chars: mirrored characters for RTL, vertical forms when the
  // font lacks `vert` (AAT fonts carry vertical forms in morx).
  for (GlyphInfo& g : b.info) {
    uint32_t glyph = 0;
    if (r.targetBackward) {
      uint32_t m = unicode::bidiMirror(g.codepoint);
      if (m != g.codepoint && f.glyph(m, glyph)) g.codepoint = m;
    }
    if (!r.horizontalRun) {
      uint32_t v = verticalCharFor(g.codepoint);
      if (v != g.codepoint && f.glyph(v, glyph)) g.codepoint = v;
    }
  }
  Normalizer n{b, f, hasCgj};
  n.run();
  if (r.plan.fallbackMarkPositioning)
    for (GlyphInfo& g : b.info)
      if (static_cast<GeneralCategory>(g.generalCategory) == GeneralCategory::Mn)
        g.combiningClass = recategorize(g.codepoint, g.combiningClass);
  for (GlyphInfo& g : b.info) g.codepoint = g.glyphIndex;
  // Glyph classes: GDEF when present, else General_Category Mn (not ignorable).
  Blob gdef(f.data.gdef());
  if (gdef.u32(0) && gdef.u16(4)) b.glyphClassDef = gdef.sub(gdef.u16(4));
  for (GlyphInfo& g : b.info) {
    if (!b.glyphClassDef.empty()) b.setGlyphProps(g);
    else if (static_cast<GeneralCategory>(g.generalCategory) == GeneralCategory::Mn && !defaultIgnorable(g))
      g.flags |= kIsMark;
  }
  return b.successful;
}

void emit(ShapingRun& r, const FontAccess& f, size_t start, size_t end, const ShapeOptions& options, ShapeResult& result) {
  Buffer& b = r.b;
  propagateFlags(b);
  result = ShapeResult();
  result.font = RefPtr<Font>(const_cast<Font*>(&f.font));
  result.textStart = start;
  result.textEnd = end;
  result.direction = options.direction;
  float scale = f.font.scale();
  unsigned n = b.len();
  for (unsigned i = 0; i < n; ++i) {
    const GlyphInfo& g = b.info[i];
    const GlyphPos& p = b.pos[i];
    ShapedGlyph s{static_cast<GlyphId>(g.codepoint & 0xFFFF), 0, gfx::Point(p.xOffset * scale, -p.yOffset * scale),
                  g.cluster, false};
    float hAdvance = static_cast<float>(f.data.advance(s.glyph)) * scale;
    s.advance = r.horizontalRun ? p.xAdvance * scale : -p.yAdvance * scale;
    s.verticalAdvance = r.horizontalRun ? static_cast<float>(f.data.verticalAdvance(s.glyph)) * scale : s.advance;
    s.verticalOrigin = gfx::Point(hAdvance / 2, f.font.metrics().ascent);
    // The logically first glyph of each cluster carries the break flag: the
    // first in visual order for LTR, the last for RTL (glyphs are reversed).
    bool clusterStart = r.targetBackward ? (i + 1 == n || b.info[i + 1].cluster != g.cluster)
                                         : (i == 0 || b.info[i - 1].cluster != g.cluster);
    s.safeToBreakBefore = clusterStart && !(g.mask & kUnsafeToBreak);
    s.unsafeToConcat = (g.mask & kUnsafeToConcat) != 0;
    result.width += s.advance;
    result.glyphs.push_back(s);
  }
}

}  // namespace

aat::Plan aat::planFor(const FontData& data, const ShapeOptions& options) {
  Plan plan;
  bool horizontal = options.orientation != GlyphOrientation::VerticalUpright;
  Blob gsub(data.gsub()), gpos(data.gpos());
  bool hasGsub = gsub.u16(0) == 1, hasGposTable = gpos.u16(0) == 1;
  bool hasMorx = Blob(data.morx()).u16(0) >= 2;
  plan.applyMorx = hasMorx && (horizontal || !hasGsub);
  ShaperKind kind = categorize(options.script, horizontal, chosenScript(gsub, options.script));
  plan.defaultShaper = kind == ShaperKind::Default;  // under morx a complex shaper becomes "dumber"
  bool zeroMarks = scriptZeroMarks(kind), fallbackPosition = scriptFallbackPosition(kind);
  bool hasKerx = Blob(data.kerx()).u16(0) >= 2;
  bool gsubApplies = !plan.applyMorx && hasGsub;
  if (hasKerx && !(gsubApplies && hasGposTable)) plan.applyKerx = true;
  else if (hasGposTable) plan.applyGpos = true;
  bool gposKern = hasGposTable && gposHasFeature(gpos, options.script, horizontal ? tagOf("kern") : tagOf("vkrn"));
  Blob kern(data.kern());
  if (!plan.applyKerx && (!gposKern || !plan.applyGpos)) {
    if (hasKerx) plan.applyKerx = true;
    else if (hasData(data.kern())) plan.applyKern = fallbackPosition;
  }
  plan.zeroMarks = zeroMarks && !plan.applyKerx && (!plan.applyKern || !kernHasStateMachine(kern));
  plan.adjustMarkOffsets = !plan.applyGpos && !plan.applyKerx && (!plan.applyKern || !kernHasCrossStream(kern));
  plan.fallbackMarkPositioning = plan.adjustMarkOffsets && fallbackPosition;
  // Apple Color Emoji relies on marks not being shifted under morx (HarfBuzz issue 2967).
  if (plan.applyMorx) plan.adjustMarkOffsets = false;
  plan.applyTrak = hasData(data.table(tagOf("trak"))) && hasData(data.table(tagOf("STAT")));
  return plan;
}

bool shapeWithAAT(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options, ShapeResult& result) {
  end = std::min(end, text.size());
  if (start >= end) return false;
  const FontData& data = font.data();
  ShapingRun r;
  r.plan = aat::planFor(data, options);
  r.options = &options;
  bool hasGsub = Blob(data.gsub()).u16(0) == 1;
  bool aatPositioningOnly = !hasGsub && !r.plan.applyGpos && r.plan.defaultShaper && (r.plan.applyKerx || r.plan.applyTrak);
  if (!r.plan.applyMorx && !aatPositioningOnly) return false;
  FontAccess f{font, data, static_cast<unsigned>(std::max(data.glyphCount(), 0))};
  if (!prepareRun(r, f, text, start, end, options)) return false;
  Buffer& b = r.b;
  if (r.plan.applyMorx) {
    Blob morx(data.morx());
    std::vector<Feature> features = userFeatures(options);
    std::vector<FeatureSetting> settings = mapFeatures(Blob(data.table(tagOf("feat"))), features);
    std::vector<uint32_t> flags = compileChainFlags(morx, Blob(data.table(tagOf("ltag"))), settings, options.language);
    applyMorx(morx, flags, b, f.numGlyphs);
    // A hostile table that exhausted the operation budget falls back to the
    // OpenType path rather than producing a half-transformed buffer.
    if (!b.successful) return false;
    if (r.plan.applyGpos && b.hasDeleted)
      b.deleteGlyphsInplace([](const GlyphInfo& g) { return (g.flags & kAatDeleted) != 0; });
  }
  KernParams kp;
  kp.numGlyphs = f.numGlyphs;
  std::vector<Feature> features = userFeatures(options);
  kp.kerningRequested = r.horizontalRun || featureValue(features, tagOf("vkrn"), 0) != 0;
  position(r, f, kp);
  substitutePost(r, f);
  emit(r, f, start, end, options, result);
  return true;
}

void applyAATPositioning(const Font& font, StringView text, const ShapeOptions& options, bool gsubApplied,
                         ShapeResult& result) {
  const FontData& data = font.data();
  aat::Plan plan = aat::planFor(data, options);
  bool hasGpos = Blob(data.gpos()).u16(0) == 1;
  bool kerx = Blob(data.kerx()).u16(0) >= 2 && !(gsubApplied && hasGpos);
  if ((!kerx && !plan.applyTrak) || result.glyphs.empty() || font.scale() <= 0) return;
  bool horizontal = options.orientation != GlyphOrientation::VerticalUpright;
  bool rtl = horizontal && options.direction == gfx::TextDirection::Rtl;
  // Rebuild a logical-order buffer in font units from the shaped glyphs.
  Buffer b;
  b.vertical = !horizontal;
  b.backward = rtl;
  size_t n = result.glyphs.size();
  float inv = 1 / font.scale();
  std::vector<Feature> features = userFeatures(options);
  bool kernOn = horizontal ? featureValue(features, tagOf("kern"), 1) != 0 : featureValue(features, tagOf("vkrn"), 0) != 0;
  for (size_t k = 0; k < n; ++k) {
    const ShapedGlyph& s = result.glyphs[rtl ? n - 1 - k : k];
    GlyphInfo g;
    g.codepoint = s.glyph;
    g.cluster = s.cluster;
    g.mask = kernOn ? kKernMask : 0;
    size_t at = s.cluster;
    uint32_t cp = at < text.size() ? decodeUtf16(text, at) : 0;
    g.generalCategory = static_cast<uint8_t>(unicode::generalCategory(cp));
    if (isDefaultIgnorable(cp)) g.flags |= kIgnorable;
    if (k && b.info.back().cluster == g.cluster) g.flags |= kContinuation;
    b.info.push_back(g);
    GlyphPos p;
    if (horizontal) p.xAdvance = s.advance * inv;
    else p.yAdvance = -s.advance * inv;
    p.xOffset = s.offset.x * inv;
    p.yOffset = -s.offset.y * inv;
    b.pos.push_back(p);
  }
  Blob gdef(data.gdef());
  if (gdef.u32(0) && gdef.u16(4)) b.glyphClassDef = gdef.sub(gdef.u16(4));
  for (GlyphInfo& g : b.info) {
    if (!b.glyphClassDef.empty()) b.setGlyphProps(g);
    else if (static_cast<GeneralCategory>(g.generalCategory) == GeneralCategory::Mn && !(g.flags & kIgnorable))
      g.flags |= kIsMark;
  }
  b.resetLimits();
  if (kerx) {
    KernParams kp;
    kp.numGlyphs = static_cast<unsigned>(std::max(data.glyphCount(), 0));
    kp.kerningRequested = horizontal || kernOn;
    applyKerx(Blob(data.kerx()), Blob(data.table(tagOf("ankr"))), b, kp);
  }
  if (plan.applyTrak) applyTracking(Blob(data.table(tagOf("trak"))), font.size(), b);
  propagateAttachments(b);
  result.width = 0;
  for (size_t k = 0; k < n; ++k) {
    ShapedGlyph& s = result.glyphs[rtl ? n - 1 - k : k];
    const GlyphPos& p = b.pos[k];
    s.advance = (horizontal ? p.xAdvance : -p.yAdvance) * font.scale();
    s.offset = gfx::Point(p.xOffset * font.scale(), -p.yOffset * font.scale());
    if (b.info[k].mask & kUnsafeToBreak) s.safeToBreakBefore = false;
    if (b.info[k].mask & kUnsafeToConcat) s.unsafeToConcat = true;
    result.width += s.advance;
  }
}

}  // namespace web::fonts
