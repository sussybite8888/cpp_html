// Owner: shaping-ot. The OpenType shaping pipeline: HarfBuzz's hb_ot_shape_internal (hb-ot-shape.cc) with
// normalization (hb-ot-shape-normalize.cc), fallback mark positioning and space widths (hb-ot-shape-fallback.cc),
// the shape-plan decisions of hb_ot_shape_planner_t, and Blink's FontFeatures order for user features.
//
// Order of operations per run (hb_ot_shape_internal): feature masks, Unicode properties, grapheme clusters,
// native direction, mirroring / vertical forms, normalization against the font's cmap, glyph classes, GSUB
// (stage by stage), default advances, GPOS / kerx / kern / trak, mark zeroing, default-ignorable zeroing,
// attachment offsets, fallback mark positioning, visual reordering, default-ignorable hiding, cluster flags.
#include "fonts/shaping/ot_shape.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <string>

#include "base/utf.h"
#include "fonts/shaping/aat/aat_internal.h"
#include "fonts/shaping/aat/aat_shaper.h"
#include "fonts/shaping/complex/complex_shaper.h"
#include "unicode/properties.h"

namespace web::fonts::ot {

namespace {

using unicode::GeneralCategory;
using unicode::Script;

constexpr uint8_t gcOf(GeneralCategory g) { return static_cast<uint8_t>(g); }

// --- Unicode properties (hb-unicode.hh) -----------------------------------------------------------------

// HarfBuzz's Default_Ignorable set: Unicode's minus U+115F, U+1160, U+3164, U+FFA0 and U+1BCA0..1BCA3, which
// fonts implement as spacing glyphs.
bool hbDefaultIgnorable(uint32_t c) {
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
bool isRegionalIndicator(uint32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }

// _hb_modified_combining_class: Hebrew points in SBL order, Arabic shadda first, Telugu length marks, Thai
// sara u/uu and Tibetan vowel signs moved, and the SAKOT / PADMA / TSA-PHRU hacks.
uint8_t modifiedCombiningClass(uint32_t u) {
  if (u == 0x1A60 || u == 0x0FC6) return 254;
  if (u == 0x0F39) return 127;
  static constexpr uint8_t kHebrewArabicSyriac[27] = {22, 15, 16, 17, 23, 18, 19, 20, 21, 14, 24, 12, 25, 13,
                                                      10, 11, 26, 28, 29, 30, 31, 32, 33, 27, 34, 35, 36};
  uint8_t ccc = unicode::combiningClass(u);
  if (ccc >= 10 && ccc <= 36) return kHebrewArabicSyriac[ccc - 10];
  switch (ccc) {
    case 84: return 4;
    case 91: return 5;
    case 103: return 3;
    case 130: return 132;
    case 132: return 131;
    default: return ccc;
  }
}

// hb_unicode_funcs_t::space_fallback_type: the em fraction of a Zs character (1..16), or the special kinds.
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

// _hb_glyph_info_set_unicode_props.
void setUnicodeProps(GlyphInfo& g, Buffer& b) {
  uint32_t u = g.codepoint;
  g.generalCategory = gcOf(unicode::generalCategory(u));
  g.uflags = 0;
  g.combiningClass = 0;
  if (u < 0x80) return;
  b.hasNonAscii = true;
  if (hbDefaultIgnorable(u)) {
    b.hasDefaultIgnorables = true;
    g.uflags |= kIgnorable;
    if (u == 0x200C) g.uflags |= kZwnj;
    else if (u == 0x200D) g.uflags |= kZwj;
    // Mongolian free variation selectors and TAG characters are hidden but not ignorable during GSUB.
    else if ((u >= 0x180B && u <= 0x180D) || u == 0x180F || (u >= 0xE0020 && u <= 0xE007F)) g.uflags |= kHidden;
    else if (u == 0x034F) {  // CGJ is not skipped during GSUB either (HarfBuzz #554)
      b.hasCgj = true;
      g.uflags |= kHidden;
    }
  }
  if (isMarkGc(g.generalCategory)) {
    g.uflags |= kContinuation;
    g.combiningClass = modifiedCombiningClass(u);
  }
}

// hb_set_unicode_props: marks, emoji modifiers, regional indicator pairs, ZWJ + Extended_Pictographic and the
// non-mark Other_Grapheme_Extend characters continue the previous grapheme.
void setUnicodeProps(Buffer& b) {
  std::vector<GlyphInfo>& info = b.info;
  for (size_t i = 0; i < info.size(); ++i) {
    setUnicodeProps(info[i], b);
    uint32_t u = info[i].codepoint;
    auto gc = static_cast<GeneralCategory>(info[i].generalCategory);
    if (gc == GeneralCategory::Ll || gc == GeneralCategory::Lu || gc == GeneralCategory::Lt ||
        gc == GeneralCategory::Lo || gc == GeneralCategory::Zs)
      continue;
    if (gc == GeneralCategory::Sk && u >= 0x1F3FB && u <= 0x1F3FF) {
      info[i].uflags |= kContinuation;
    } else if (i && isRegionalIndicator(u)) {
      if (isRegionalIndicator(info[i - 1].codepoint) && !isContinuation(info[i - 1])) info[i].uflags |= kContinuation;
    } else if (info[i].uflags & kZwj) {
      info[i].uflags |= kContinuation;
      if (i + 1 < info.size() && unicode::isExtendedPictographic(info[i + 1].codepoint)) {
        ++i;
        setUnicodeProps(info[i], b);
        info[i].uflags |= kContinuation;
      }
    } else if ((u >= 0xFF9E && u <= 0xFF9F) || (u >= 0xE0020 && u <= 0xE007F)) {
      info[i].uflags |= kContinuation;
    }
  }
}

// hb_form_clusters: one cluster per grapheme (HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES).
void formClusters(Buffer& b) {
  if (!b.hasNonAscii) return;
  unsigned start = 0;
  for (unsigned i = 1; i <= b.len(); ++i)
    if (i == b.len() || !isContinuation(b.info[i])) {
      b.mergeClusters(start, i);
      start = i;
    }
}

// hb_script_get_horizontal_direction.
enum class NativeDir { Ltr, Rtl, Invalid };
NativeDir nativeDirection(Script s) {
  switch (s) {
    case Script::Arabic: case Script::Hebrew: case Script::Syriac: case Script::Thaana: case Script::Cypriot:
    case Script::Kharoshthi: case Script::Phoenician: case Script::Nko: case Script::Lydian: case Script::Avestan:
    case Script::Imperial_Aramaic: case Script::Inscriptional_Pahlavi: case Script::Inscriptional_Parthian:
    case Script::Old_South_Arabian: case Script::Old_Turkic: case Script::Samaritan: case Script::Mandaic:
    case Script::Meroitic_Cursive: case Script::Meroitic_Hieroglyphs: case Script::Manichaean:
    case Script::Mende_Kikakui: case Script::Nabataean: case Script::Old_North_Arabian: case Script::Palmyrene:
    case Script::Psalter_Pahlavi: case Script::Hatran: case Script::Adlam: case Script::Hanifi_Rohingya:
    case Script::Old_Sogdian: case Script::Sogdian: case Script::Elymaic: case Script::Chorasmian:
    case Script::Yezidi: case Script::Old_Uyghur: case Script::Garay: case Script::Sidetic:
      return NativeDir::Rtl;
    case Script::Old_Hungarian: case Script::Old_Italic: case Script::Runic: case Script::Tifinagh:
      return NativeDir::Invalid;  // either direction is native
    default:
      return NativeDir::Ltr;
  }
}

// hb_ensure_native_direction: shape in the script's own direction; digit and regional-indicator runs in RTL
// scripts are native LTR (HarfBuzz #501, #3314).
void ensureNativeDirection(Buffer& b) {
  NativeDir native = nativeDirection(b.script);
  Direction horizontal = native == NativeDir::Rtl ? Direction::Rtl : Direction::Ltr;
  if (native == NativeDir::Rtl && b.direction == Direction::Ltr) {
    bool number = false, letter = false, ri = false;
    for (const GlyphInfo& g : b.info) {
      auto gc = static_cast<GeneralCategory>(g.generalCategory);
      if (gc == GeneralCategory::Nd) number = true;
      else if (gc >= GeneralCategory::Lu && gc <= GeneralCategory::Lo) {
        letter = true;
        break;
      } else if (isRegionalIndicator(g.codepoint)) ri = true;
    }
    if ((number || ri) && !letter) horizontal = Direction::Ltr;
  }
  bool reverse = isHorizontal(b.direction) ? (native != NativeDir::Invalid && b.direction != horizontal)
                                           : b.direction != Direction::Ttb;
  if (reverse) {
    b.reverseGraphemes();
    b.direction = reverseDirection(b.direction);
  }
}

// hb_vert_char_for: vertical presentation forms used when the font has no `vert` feature.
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

// --- Normalization (hb-ot-shape-normalize.cc) ---------------------------------------------------------------

struct Normalizer {
  const Plan& plan;
  Buffer& b;
  const FontScale& font;
  const ShaperHooks& hooks;

  void nextChar(uint32_t glyph) {
    b.cur().glyphIndex = glyph;
    b.nextGlyph();
  }
  void outputChar(uint32_t u, uint32_t glyph) {
    b.cur().glyphIndex = glyph;
    GlyphInfo* g = b.outputGlyph(u);
    if (g) setUnicodeProps(*g, b);
  }
  unsigned decompose(bool shortest, uint32_t ab, int depth = 0) {
    uint32_t a = 0, c = 0, aGlyph = 0, cGlyph = 0;
    if (depth > 16 || !hooks.decompose(ab, a, c) || (c && !font.nominalGlyph(c, cGlyph))) return 0;
    bool hasA = font.nominalGlyph(a, aGlyph);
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
    if (shortest && font.nominalGlyph(u, glyph)) return nextChar(glyph);
    if (decompose(shortest, u)) return b.skipGlyph();
    if (!shortest && font.nominalGlyph(u, glyph)) return nextChar(glyph);
    if (b.cur().generalCategory == gcOf(GeneralCategory::Zs)) {
      uint8_t type = spaceFallbackType(u);
      uint32_t space = 0;
      if (type != kNotSpace && font.nominalGlyph(0x20, space)) {
        b.cur().spaceType = type;
        b.hasSpaceFallback = true;
        return nextChar(space);
      }
    }
    if (u == 0x2011) {  // NON-BREAKING HYPHEN, the only no-break variant that is not a space
      uint32_t other = 0;
      if (font.nominalGlyph(0x2010, other)) return nextChar(other);
    }
    nextChar(glyph);
  }
  void setGlyph(GlyphInfo& g) {
    uint32_t glyph = 0;
    font.nominalGlyph(g.codepoint, glyph);
    g.glyphIndex = glyph;
  }
  // HarfBuzz gives up normalizing a cluster with a variation selector: the base maps through cmap 14.
  void variationSelectorCluster(unsigned end) {
    while (b.idx + 1 < end && b.successful) {
      if (isVariationSelector(b.cur(1).codepoint)) {
        uint32_t glyph = 0;
        if (font.variationGlyph(b.cur().codepoint, b.cur(1).codepoint, glyph)) {
          b.cur().glyphIndex = glyph;
          uint32_t u = b.cur().codepoint;
          b.replaceGlyphs(2, 1, &u);
        } else {
          setGlyph(b.cur());
          b.nextGlyph();
          b.cur().uflags |= kVariationSelectorFallback;
          setGlyph(b.cur());
          b.nextGlyph();
        }
        while (b.idx < end && b.successful && isVariationSelector(b.cur().codepoint)) {
          setGlyph(b.cur());
          b.nextGlyph();
        }
      } else {
        setGlyph(b.cur());
        b.nextGlyph();
      }
    }
    if (b.idx < end && b.successful) {
      setGlyph(b.cur());
      b.nextGlyph();
    }
  }
  void run() {
    if (b.info.empty()) return;
    NormalizationMode mode = hooks.normalizationPreference();
    if (mode == NormalizationMode::Auto) mode = NormalizationMode::ComposedDiacritics;
    bool alwaysShortCircuit = mode == NormalizationMode::None;
    bool mightShortCircuit = alwaysShortCircuit || (mode != NormalizationMode::Decomposed &&
                                                    mode != NormalizationMode::ComposedDiacriticsNoShortCircuit);
    // Round 1: decompose. Runs without marks keep the font's glyphs; a base followed by marks is decomposed so
    // that it can recompose with them below.
    bool allSimple = true;
    unsigned count = b.len();
    b.clearOutput();
    b.idx = 0;
    do {
      unsigned end = b.idx + 1;
      while (end < count && !isUnicodeMark(b.info[end])) ++end;
      if (end < count) --end;  // leave one base for the marks to cluster with
      while (b.idx < end && b.successful) decomposeCurrent(mightShortCircuit);
      if (b.idx >= count || !b.successful) break;
      allSimple = false;
      end = b.idx + 1;
      while (end < count && isUnicodeMark(b.info[end])) ++end;
      bool hasVs = false;
      for (unsigned i = b.idx; i < end; ++i) hasVs |= isVariationSelector(b.info[i].codepoint);
      if (b.idx + 1 == end) decomposeCurrent(mightShortCircuit);
      else if (hasVs) variationSelectorCluster(end);
      else
        while (b.idx < end && b.successful) decomposeCurrent(alwaysShortCircuit);
    } while (b.idx < count && b.successful);
    b.sync();
    // Round 2: reorder marks by modified combining class (sequences up to HB_OT_SHAPE_MAX_COMBINING_MARKS).
    if (!allSimple) {
      for (unsigned i = 0; i < b.len(); ++i) {
        if (!isUnicodeMark(b.info[i]) || !b.info[i].combiningClass) continue;
        unsigned end = i + 1;
        while (end < b.len() && isUnicodeMark(b.info[end]) && b.info[end].combiningClass) ++end;
        if (end - i <= 32) {
          b.sort(i, end, [](const GlyphInfo& x, const GlyphInfo& y) {
            return x.combiningClass < y.combiningClass ? -1 : x.combiningClass > y.combiningClass ? 1 : 0;
          });
          hooks.reorderMarks(plan, b, i, end);
        }
        i = end;
      }
    }
    // A CGJ that blocked no reordering becomes skippable (HarfBuzz #554).
    if (b.hasCgj)
      for (unsigned i = 1; i + 1 < b.len(); ++i)
        if (b.info[i].codepoint == 0x034F &&
            (!cc(b.info[i + 1]) || cc(b.info[i - 1]) <= cc(b.info[i + 1])))
          b.info[i].uflags &= static_cast<uint16_t>(~kHidden);
    // Round 3: recompose marks with their starter when the font has the composite (not ccc=0 characters with
    // their previous starter: Hangul fonts do not mix precomposed syllables and jamo).
    if (allSimple || (mode != NormalizationMode::ComposedDiacritics && mode != NormalizationMode::ComposedDiacriticsNoShortCircuit))
      return;
    b.clearOutput();
    count = b.len();
    unsigned starter = 0;
    b.nextGlyph();
    while (b.idx < count && b.successful) {
      uint32_t composed = 0, glyph = 0;
      if (isUnicodeMark(b.cur()) && (starter == b.out.size() - 1 || cc(b.prev()) < cc(b.cur())) &&
          hooks.compose(b.out[starter].codepoint, b.cur().codepoint, composed) && font.nominalGlyph(composed, glyph)) {
        if (!b.nextGlyph()) break;
        b.mergeOutClusters(starter, static_cast<unsigned>(b.out.size()));
        b.out.pop_back();
        b.out[starter].codepoint = composed;
        b.out[starter].glyphIndex = glyph;
        setUnicodeProps(b.out[starter], b);
        continue;
      }
      if (!b.nextGlyph()) break;
      if (cc(b.prev()) == 0) starter = static_cast<unsigned>(b.out.size()) - 1;
    }
    b.sync();
  }
  static uint8_t cc(const GlyphInfo& g) { return isUnicodeMark(g) ? g.combiningClass : 0; }
};

// --- Fallback mark positioning (hb-ot-shape-fallback.cc) ----------------------------------------------------

enum : uint8_t {
  kAttachedBelowLeft = 200, kAttachedBelow = 202, kAttachedAbove = 214, kAttachedAboveRight = 216,
  kBelowLeft = 218, kBelow = 220, kBelowRight = 222, kAboveLeft = 228, kAbove = 230, kAboveRight = 232,
  kDoubleBelow = 233, kDoubleAbove = 234,
};

// recategorize_combining_class: Thai/Lao specials, then HarfBuzz's modified classes mapped to positions.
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
    case 22: case 15: case 16: case 17: case 23: case 18: case 19: case 20: case 21: case 24: case 25: return kBelow;
    case 13: return kAttachedAbove;
    case 10: return kAboveRight;
    case 11: case 14: return kAboveLeft;
    case 26: return kAbove;
    case 28: case 29: case 31: case 32: case 27: case 34: case 35: case 36: return kAbove;
    case 30: case 33: return kBelow;
    case 3: return kBelowRight;
    case 107: return kAboveRight;
    case 118: return kBelow;
    case 122: return kAbove;
    case 129: return kBelow;
    case 132: return kAbove;
    case 131: return kBelow;
    default: return klass;
  }
}

using Extents = FontScale::Extents;

void positionMark(const FontScale& font, Buffer& b, Extents& base, unsigned i, uint8_t klass) {
  Extents mark;
  if (!font.extents(b.info[i].codepoint, mark)) return;
  int64_t yGap = font.yScale / 16;
  GlyphPos& pos = b.pos[i];
  pos.xOffset = pos.yOffset = 0;
  // X positioning; LEFT and RIGHT marks are not positioned.
  switch (klass) {
    case kDoubleBelow:
    case kDoubleAbove:
      if (b.direction == Direction::Ltr) {
        pos.xOffset += base.xBearing + base.width - mark.width / 2 - mark.xBearing;
        break;
      }
      if (b.direction == Direction::Rtl) {
        pos.xOffset += base.xBearing - mark.width / 2 - mark.xBearing;
        break;
      }
      [[fallthrough]];
    default:  // centered
      pos.xOffset += base.xBearing + (base.width - mark.width) / 2 - mark.xBearing;
      break;
    case kAttachedBelowLeft: case kBelowLeft: case kAboveLeft:
      pos.xOffset += base.xBearing - mark.xBearing;
      break;
    case kAttachedAboveRight: case kBelowRight: case kAboveRight:
      pos.xOffset += base.xBearing + base.width - mark.width - mark.xBearing;
      break;
  }
  // Y positioning.
  switch (klass) {
    case kDoubleBelow: case kBelowLeft: case kBelow: case kBelowRight:
      base.height -= yGap;
      [[fallthrough]];
    case kAttachedBelowLeft: case kAttachedBelow:
      pos.yOffset = base.yBearing + base.height - mark.yBearing;
      if ((yGap > 0) == (pos.yOffset > 0)) {  // never shift "below" marks up
        base.height -= pos.yOffset;
        pos.yOffset = 0;
      }
      base.height += mark.height;
      break;
    case kDoubleAbove: case kAboveLeft: case kAbove: case kAboveRight:
      base.yBearing += yGap;
      base.height -= yGap;
      [[fallthrough]];
    case kAttachedAbove: case kAttachedAboveRight:
      pos.yOffset = base.yBearing - (mark.yBearing + mark.height);
      if ((yGap > 0) != (pos.yOffset > 0)) {  // don't shift "above" marks down too much
        int64_t correction = -pos.yOffset / 2;
        base.yBearing += correction;
        base.height -= correction;
        pos.yOffset += correction;
      }
      base.yBearing -= mark.height;
      base.height += mark.height;
      break;
    default:
      break;
  }
}

void zeroMarkAdvances(Buffer& b, unsigned start, unsigned end, bool adjustOffsets) {
  for (unsigned i = start; i < end; ++i)
    if (isUnicodeMark(b.info[i])) {
      if (adjustOffsets) {
        b.pos[i].xOffset -= b.pos[i].xAdvance;
        b.pos[i].yOffset -= b.pos[i].yAdvance;
      }
      b.pos[i].xAdvance = b.pos[i].yAdvance = 0;
    }
}

void positionAroundBase(const Plan& plan, const FontScale& font, Buffer& b, unsigned base, unsigned end, bool adjustOffsets) {
  b.unsafeToBreak(base, end);
  Extents baseExtents;
  if (!font.extents(b.info[base].codepoint, baseExtents)) {
    zeroMarkAdvances(b, base + 1, end, adjustOffsets);
    return;
  }
  baseExtents.yBearing += b.pos[base].yOffset;
  // The horizontal advance positions horizontally (HarfBuzz #1532), also for zero-ink bases.
  baseExtents.xBearing = 0;
  baseExtents.width = font.hAdvance(b.info[base].codepoint);
  unsigned id = ligId(b.info[base]);
  int numComponents = static_cast<int>(ligNumComps(b.info[base]));
  int64_t xOffset = 0, yOffset = 0;
  if (isForward(b.direction)) {
    xOffset -= b.pos[base].xAdvance;
    yOffset -= b.pos[base].yAdvance;
  }
  Extents componentExtents = baseExtents, clusterExtents = baseExtents;
  int lastComponent = -1;
  unsigned lastClass = 255;
  for (unsigned i = base + 1; i < end; ++i) {
    uint8_t klass = isUnicodeMark(b.info[i]) ? b.info[i].combiningClass : 0;
    if (klass) {
      if (numComponents > 1) {
        int component = static_cast<int>(ligComp(b.info[i])) - 1;
        if (!id || id != ligId(b.info[i]) || component >= numComponents) component = numComponents - 1;
        if (lastComponent != component) {
          lastComponent = component;
          lastClass = 255;
          componentExtents = baseExtents;
          Direction horizontal = isHorizontal(plan.direction) ? plan.direction
                                 : nativeDirection(plan.script) == NativeDir::Rtl ? Direction::Rtl : Direction::Ltr;
          if (horizontal == Direction::Ltr) componentExtents.xBearing += (component * componentExtents.width) / numComponents;
          else componentExtents.xBearing += ((numComponents - 1 - component) * componentExtents.width) / numComponents;
          componentExtents.width /= numComponents;
        }
      }
      if (lastClass != klass) {
        lastClass = klass;
        clusterExtents = componentExtents;
      }
      positionMark(font, b, clusterExtents, i, klass);
      b.pos[i].xAdvance = b.pos[i].yAdvance = 0;
      b.pos[i].xOffset += xOffset;
      b.pos[i].yOffset += yOffset;
    } else if (isForward(b.direction)) {
      xOffset -= b.pos[i].xAdvance;
      yOffset -= b.pos[i].yAdvance;
    } else {
      xOffset += b.pos[i].xAdvance;
      yOffset += b.pos[i].yAdvance;
    }
  }
}

void positionCluster(const Plan& plan, const FontScale& font, Buffer& b, unsigned start, unsigned end, bool adjustOffsets) {
  if (end - start < 2) return;
  for (unsigned i = start; i < end; ++i) {
    if (isUnicodeMark(b.info[i])) continue;
    unsigned j = i + 1;
    for (; j < end; ++j) {
      if (isHidden(b.info[j]) || isDefaultIgnorable(b.info[j])) continue;
      if (!isUnicodeMark(b.info[j])) break;
    }
    positionAroundBase(plan, font, b, i, j, adjustOffsets);
    i = j - 1;
  }
}

void fallbackMarkPosition(const Plan& plan, const FontScale& font, Buffer& b, bool adjustOffsets) {
  unsigned start = 0, count = b.len();
  for (unsigned i = 1; i < count; ++i) {
    const GlyphInfo& g = b.info[i];
    if (!isUnicodeMark(g) && !isHidden(g) && !isDefaultIgnorable(g)) {
      positionCluster(plan, font, b, start, i, adjustOffsets);
      start = i;
    }
  }
  positionCluster(plan, font, b, start, count, adjustOffsets);
}

// _hb_ot_shape_fallback_spaces: widths of Zs characters the font lacks, from the em or the font's digits.
void fallbackSpaces(const FontScale& font, Buffer& b) {
  bool horizontal = isHorizontal(b.direction);
  for (unsigned i = 0; i < b.len(); ++i) {
    const GlyphInfo& g = b.info[i];
    if (g.generalCategory != gcOf(GeneralCategory::Zs) || isLigated(g)) continue;
    GlyphPos& p = b.pos[i];
    uint8_t type = g.spaceType;
    uint32_t glyph = 0;
    switch (type) {
      case kNotSpace:
      case kSpace:
        break;
      case kSpaceEm: case kSpaceEm2: case kSpaceEm3: case kSpaceEm4: case kSpaceEm5: case kSpaceEm6: case kSpaceEm16:
        if (horizontal) p.xAdvance = (font.xScale + type / 2) / type;
        else p.yAdvance = -(font.yScale + type / 2) / type;
        break;
      case kSpace4Em18:
        if (horizontal) p.xAdvance = font.xScale * 4 / 18;
        else p.yAdvance = -font.yScale * 4 / 18;
        break;
      case kSpaceFigure:
        for (uint32_t d = '0'; d <= '9'; ++d)
          if (font.nominalGlyph(d, glyph)) {
            if (horizontal) p.xAdvance = font.hAdvance(glyph);
            else p.yAdvance = -font.vAdvance(glyph);
            break;
          }
        break;
      case kSpacePunctuation:
        if (font.nominalGlyph('.', glyph) || font.nominalGlyph(',', glyph)) {
          if (horizontal) p.xAdvance = font.hAdvance(glyph);
          else p.yAdvance = -font.vAdvance(glyph);
        }
        break;
      case kSpaceNarrow:  // half a space
        if (horizontal) p.xAdvance /= 2;
        else p.yAdvance /= 2;
        break;
      default:
        break;
    }
  }
}

// --- AAT positioning in the OpenType path (kerx, kern, trak through shaping/aat) ---------------------------

void applyAatPositioning(const Plan& plan, const FontScale& font, Buffer& b) {
  if (!plan.applyKerx && !plan.applyKern && !plan.applyTrak) return;
  const FontData& d = plan.face->data();
  const double toUnits = font.xScale ? static_cast<double>(plan.face->upem) / static_cast<double>(font.xScale) : 0;
  const double fromUnits = static_cast<double>(font.xScale) / plan.face->upem;
  aat::Buffer ab;
  ab.vertical = !isHorizontal(b.direction);
  ab.backward = isBackward(b.direction);
  for (unsigned i = 0; i < b.len(); ++i) {
    const GlyphInfo& g = b.info[i];
    aat::GlyphInfo a;
    a.codepoint = g.codepoint;
    a.cluster = g.cluster;
    a.mask = (g.mask & kGlyphFlagsDefined) | ((g.mask & plan.kernMask) ? aat::kKernMask : 0);
    a.generalCategory = g.generalCategory;
    if (isMark(g)) a.flags |= aat::kIsMark;
    if (isDefaultIgnorable(g)) a.flags |= aat::kIgnorable;
    if (isHidden(g)) a.flags |= aat::kHidden;
    if (isContinuation(g)) a.flags |= aat::kContinuation;
    ab.info.push_back(a);
    const GlyphPos& p = b.pos[i];
    aat::GlyphPos q;
    q.xAdvance = static_cast<float>(p.xAdvance * toUnits);
    q.yAdvance = static_cast<float>(p.yAdvance * toUnits);
    q.xOffset = static_cast<float>(p.xOffset * toUnits);
    q.yOffset = static_cast<float>(p.yOffset * toUnits);
    q.attachChain = p.attachChain;
    q.attachType = p.attachType;
    ab.pos.push_back(q);
  }
  std::vector<aat::GlyphPos> before = ab.pos;
  ab.resetLimits();
  aat::KernParams kp;
  kp.numGlyphs = plan.face->numGlyphs;
  kp.kerningRequested = plan.requestedKerning;
  if (plan.applyKerx) aat::applyKerx(aat::Blob(d.kerx()), aat::Blob(d.table(tagOf("ankr"))), ab, kp);
  if (plan.applyKern) aat::applyKern(aat::Blob(d.kern()), ab, kp);
  if (plan.applyTrak) aat::applyTracking(aat::Blob(d.table(tagOf("trak"))), font.font->size(), ab);
  if (ab.len() != b.len()) return;
  auto back = [&](float now, float was) { return static_cast<int64_t>(std::llround((now - was) * fromUnits)); };
  for (unsigned i = 0; i < b.len(); ++i) {
    GlyphPos& p = b.pos[i];
    const aat::GlyphPos& q = ab.pos[i];
    p.xAdvance += back(q.xAdvance, before[i].xAdvance);
    p.yAdvance += back(q.yAdvance, before[i].yAdvance);
    p.xOffset += back(q.xOffset, before[i].xOffset);
    p.yOffset += back(q.yOffset, before[i].yOffset);
    p.attachChain = q.attachChain;
    p.attachType = q.attachType;
    b.info[i].mask |= ab.info[i].mask & kGlyphFlagsDefined;
  }
  if (ab.hasAttachment) b.hasGposAttachment = true;
}

// --- Positioning (hb_ot_position) ---------------------------------------------------------------------------

void zeroMarkWidthsByGdef(Buffer& b, bool adjustOffsets) {
  for (unsigned i = 0; i < b.len(); ++i)
    if (isMark(b.info[i])) {
      if (adjustOffsets) {
        b.pos[i].xOffset -= b.pos[i].xAdvance;
        b.pos[i].yOffset -= b.pos[i].yAdvance;
      }
      b.pos[i].xAdvance = b.pos[i].yAdvance = 0;
    }
}

void position(const Plan& plan, const FontScale& font, Buffer& b) {
  b.clearPositions();
  // hb_ot_position_default.
  bool horizontal = isHorizontal(b.direction);
  for (unsigned i = 0; i < b.len(); ++i) {
    if (horizontal) b.pos[i].xAdvance = font.hAdvance(b.info[i].codepoint);
    else b.pos[i].yAdvance = -font.vAdvance(b.info[i].codepoint);
  }
  if (b.hasSpaceFallback) fallbackSpaces(font, b);
  // hb_ot_position_plan. Without GPOS, a zeroed mark keeps hanging over the previous glyph in forward runs.
  bool adjustOffsets = plan.adjustMarkPositioningWhenZeroing && isForward(b.direction);
  ZeroWidthMarks zero = plan.shaper->zeroWidthMarks();
  if (plan.zeroMarks && zero == ZeroWidthMarks::ByGdefEarly) zeroMarkWidthsByGdef(b, adjustOffsets);
  if (plan.applyGpos) applyLayout(1, plan, font, b);
  applyAatPositioning(plan, font, b);
  if (plan.zeroMarks && zero == ZeroWidthMarks::ByGdefLate) zeroMarkWidthsByGdef(b, adjustOffsets);
  // hb_ot_zero_width_default_ignorables.
  if (b.hasDefaultIgnorables)
    for (unsigned i = 0; i < b.len(); ++i)
      if (isDefaultIgnorable(b.info[i])) b.pos[i] = GlyphPos{0, 0, 0, 0, b.pos[i].attachChain, b.pos[i].attachType};
  propagateAttachmentOffsets(b);
  if (plan.fallbackMarkPositioning) fallbackMarkPosition(plan, font, b, adjustOffsets);
  if (isBackward(b.direction)) b.reverse();
}

// hb_ot_hide_default_ignorables: replaced by the space glyph (zero advance), or deleted without one.
void hideDefaultIgnorables(const FontScale& font, Buffer& b) {
  if (!b.hasDefaultIgnorables) return;
  uint32_t space = 0;
  if (font.nominalGlyph(' ', space)) {
    for (GlyphInfo& g : b.info)
      if (isDefaultIgnorable(g)) g.codepoint = space;
  } else {
    b.deleteGlyphsInplace([](const GlyphInfo& g) { return isDefaultIgnorable(g); });
  }
}

// hb_propagate_flags: every glyph of a cluster carries the cluster's flags.
void propagateFlags(Buffer& b) {
  if (!b.hasGlyphFlags) return;
  for (unsigned start = 0; start < b.len();) {
    unsigned end = start + 1;
    while (end < b.len() && b.info[end].cluster == b.info[start].cluster) ++end;
    uint32_t mask = 0;
    for (unsigned i = start; i < end; ++i) mask |= b.info[i].mask & kGlyphFlagsDefined;
    for (unsigned i = start; i < end; ++i) b.info[i].mask = (b.info[i].mask & ~kGlyphFlagsDefined) | mask;
    start = end;
  }
}

// hb_ot_shape_setup_masks_fraction: numerator / FRACTION SLASH / denominator digit runs get numr/frac/dnom.
void setupFractionMasks(const Plan& plan, Buffer& b) {
  if (!b.hasNonAscii || !plan.hasFrac) return;
  uint32_t pre, post;
  if (isForward(b.direction)) {
    pre = plan.numrMask | plan.fracMask;
    post = plan.fracMask | plan.dnomMask;
  } else {
    pre = plan.fracMask | plan.dnomMask;
    post = plan.numrMask | plan.fracMask;
  }
  unsigned count = b.len();
  auto digit = [&](unsigned i) { return b.info[i].generalCategory == gcOf(GeneralCategory::Nd); };
  for (unsigned i = 0; i < count; ++i) {
    if (b.info[i].codepoint != 0x2044) continue;
    unsigned start = i, end = i + 1;
    while (start && digit(start - 1)) --start;
    while (end < count && digit(end)) ++end;
    if (start == i || end == i + 1) {
      if (start == i) b.unsafeToConcat(start, start + 1);
      if (end == i + 1) b.unsafeToConcat(end - 1, end);
      continue;
    }
    b.unsafeToBreak(start, end);
    for (unsigned j = start; j < i; ++j) b.info[j].mask |= pre;
    b.info[i].mask |= plan.fracMask;
    for (unsigned j = i + 1; j < end; ++j) b.info[j].mask |= post;
    i = end - 1;
  }
}

// hb_synthesize_glyph_classes: nonspacing marks (but never default ignorables) are marks, the rest bases.
void synthesizeGlyphClasses(Buffer& b) {
  for (GlyphInfo& g : b.info)
    g.glyphProps = g.generalCategory != gcOf(GeneralCategory::Mn) || (g.uflags & kIgnorable) ? kPropsBaseGlyph : kPropsMark;
}

// --- Plans ----------------------------------------------------------------------------------------------------

const ShaperHooks& hooksFor(Script script) {
  const ComplexShaper* complex = complexShaperFor(script);
  if (const auto* hooks = dynamic_cast<const ShaperHooks*>(complex)) return *hooks;
  return defaultShaperHooks();
}

std::mutex& cacheMutex() {
  static std::mutex m;
  return m;
}

std::map<std::string, std::shared_ptr<const Plan>>& planCache() {
  static std::map<std::string, std::shared_ptr<const Plan>> cache;
  return cache;
}

}  // namespace

std::vector<Feature> userFeaturesFor(const ShapeOptions& o) {
  std::vector<Feature> f;
  if (!o.kerning) f.push_back({tagOf("kern"), 0});
  if (!o.ligatures) {
    f.push_back({tagOf("liga"), 0});
    f.push_back({tagOf("clig"), 0});
  }
  size_t author = std::min<size_t>(o.authorFeatureCount, o.features.size());
  f.insert(f.end(), o.features.begin(), o.features.end() - static_cast<long>(author));
  if (o.letterSpacing)  // Blink FontFeatures: letter-spacing turns optional ligatures off
    for (const char* t : {"liga", "clig", "calt", "dlig", "hlig"}) f.push_back({makeTag(t[0], t[1], t[2], t[3]), 0});
  f.insert(f.end(), o.features.end() - static_cast<long>(author), o.features.end());
  return f;
}

std::shared_ptr<const Face> faceFor(const Font& font) {
  std::lock_guard<std::mutex> lock(cacheMutex());
  static std::map<const FontData*, std::shared_ptr<const Face>> cache;
  const FontData* key = &font.data();
  auto it = cache.find(key);
  if (it != cache.end() && it->second->data_.get() == key) return it->second;
  if (cache.size() >= 64) cache.clear();  // entries hold their FontData, so stale keys cannot alias
  auto face = std::make_shared<const Face>(font.dataRef());
  cache[key] = face;
  return face;
}

std::shared_ptr<const Plan> planFor(const Font& font, const ShapeOptions& options, const std::vector<uint32_t>& rangeTags) {
  std::shared_ptr<const Face> face = faceFor(font);
  Direction dir = options.orientation == GlyphOrientation::VerticalUpright ? Direction::Ttb
                  : options.direction == gfx::TextDirection::Rtl          ? Direction::Rtl
                                                                          : Direction::Ltr;
  // Blink passes LayoutLocale::GetDefault() (en-US in the reference) when the text has no language.
  String language = options.language.isEmpty() ? String("en-US") : options.language;
  std::vector<Feature> features = userFeaturesFor(options);
  std::string key = std::to_string(reinterpret_cast<uintptr_t>(face.get())) + "|" + std::to_string(static_cast<int>(dir)) +
                    "|" + std::to_string(static_cast<int>(options.script)) + "|" + language.toUtf8() + "|";
  for (const Feature& f : features) key += std::to_string(f.tag) + "=" + std::to_string(f.value) + ",";
  for (uint32_t t : rangeTags) key += "R" + std::to_string(t);
  {
    std::lock_guard<std::mutex> lock(cacheMutex());
    auto it = planCache().find(key);
    if (it != planCache().end() && it->second->face == face) return it->second;
  }
  auto plan = std::make_shared<Plan>();
  plan->face = face;
  plan->direction = dir;
  plan->script = options.script;
  plan->shaper = &hooksFor(options.script);
  for (const Feature& f : features) plan->userFeatures.push_back({f.tag, f.value});
  std::vector<uint32_t> scripts = scriptTags(options.script);
  std::vector<uint32_t> languages = languageTags(language.view());
  MapBuilder mb(*face, scripts.data(), static_cast<unsigned>(scripts.size()), languages.data(),
                static_cast<unsigned>(languages.size()));
  // hb_ot_shape_collect_features.
  mb.enableFeature(tagOf("rvrn"));
  mb.addGsubPause(nullptr);
  if (dir == Direction::Ltr) {
    mb.enableFeature(tagOf("ltra"));
    mb.enableFeature(tagOf("ltrm"));
  } else if (dir == Direction::Rtl) {
    mb.enableFeature(tagOf("rtla"));
    mb.addFeature(tagOf("rtlm"));
  }
  mb.addFeature(tagOf("frac"));  // automatic fractions
  mb.addFeature(tagOf("numr"));
  mb.addFeature(tagOf("dnom"));
  mb.enableFeature(tagOf("rand"), kFeatureRandom, kMapMaxValue);
  mb.enableFeature(tagOf("trak"), kFeatureHasFallback);  // lets `trak` be disabled through features
  mb.enableFeature(tagOf("Harf"));
  mb.enableFeature(tagOf("HARF"));
  plan->shaper->collectFeatures(mb);
  mb.enableFeature(tagOf("Buzz"));
  mb.enableFeature(tagOf("BUZZ"));
  for (const char* t : {"abvm", "blwm", "ccmp", "locl"}) mb.enableFeature(makeTag(t[0], t[1], t[2], t[3]));
  mb.enableFeature(tagOf("mark"), kFeatureManualJoiners);
  mb.enableFeature(tagOf("mkmk"), kFeatureManualJoiners);
  mb.enableFeature(tagOf("rlig"));
  if (isHorizontal(dir)) {
    for (const char* t : {"calt", "clig", "curs", "dist"}) mb.enableFeature(makeTag(t[0], t[1], t[2], t[3]));
    mb.enableFeature(tagOf("kern"), kFeatureHasFallback);
    mb.enableFeature(tagOf("liga"));
    mb.enableFeature(tagOf("rclt"));
  } else {
    // Only `vert` is applied vertically, found in any script or language system (HarfBuzz #63).
    mb.enableFeature(tagOf("vert"), kFeatureGlobalSearch);
  }
  for (const Feature& f : features) mb.addFeature(f.tag, kFeatureGlobal, f.value);
  for (uint32_t t : rangeTags) mb.addFeature(t, kFeatureNone, 1);
  plan->shaper->overrideFeatures(mb);
  unsigned variations[2] = {face->gsub.findVariationsIndex(face->coords), face->gpos.findVariationsIndex(face->coords)};
  mb.compile(plan->map, variations);
  plan->shaperData = plan->shaper->createData(*plan);

  // hb_ot_shape_planner_t::compile.
  const Map& m = plan->map;
  plan->fracMask = m.oneMask(tagOf("frac"));
  plan->numrMask = m.oneMask(tagOf("numr"));
  plan->dnomMask = m.oneMask(tagOf("dnom"));
  plan->hasFrac = plan->fracMask || (plan->numrMask && plan->dnomMask);
  plan->rtlmMask = m.oneMask(tagOf("rtlm"));
  plan->hasVert = m.oneMask(tagOf("vert")) != 0;
  uint32_t kernTag = isHorizontal(dir) ? tagOf("kern") : tagOf("vkrn");
  plan->kernMask = m.mask(kernTag);
  plan->requestedKerning = plan->kernMask != 0;
  plan->trakMask = m.mask(tagOf("trak"));
  plan->requestedTracking = plan->trakMask != 0;
  plan->hasGposMark = m.oneMask(tagOf("mark")) != 0;
  const Map::FeatureMap* kern = m.find(kernTag);
  bool hasGposKern = kern && kern->index[1] != kNoIndex;
  uint32_t gposTag = plan->shaper->gposTag();
  bool disableGpos = gposTag && gposTag != m.chosenScript[1];
  // Decide who positions: GPOS, kerx or kern (the font reached this path without morx).
  bool hasGsub = face->gsub.valid(), hasGpos = !disableGpos && face->gpos.valid();
  if (face->hasKerx && !(hasGsub && hasGpos)) plan->applyKerx = true;
  else if (hasGpos) plan->applyGpos = true;
  bool fallbackPosition = plan->shaper->fallbackPosition();
  if (!plan->applyKerx && (!hasGposKern || !plan->applyGpos)) {
    if (face->hasKerx) plan->applyKerx = true;
    else if (face->hasKern) plan->applyKern = fallbackPosition;  // HarfBuzz 12: kern for fallback shapers only
  }
  aat::Blob kernTable(face->data().kern());
  plan->zeroMarks = plan->shaper->zeroWidthMarks() != ZeroWidthMarks::None && !plan->applyKerx &&
                    (!plan->applyKern || !aat::kernHasStateMachine(kernTable));
  plan->adjustMarkPositioningWhenZeroing =
      !plan->applyGpos && !plan->applyKerx && (!plan->applyKern || !aat::kernHasCrossStream(kernTable));
  plan->fallbackMarkPositioning = plan->adjustMarkPositioningWhenZeroing && fallbackPosition;
  plan->fallbackGlyphClasses = !face->gdef.hasGlyphClasses();
  plan->applyTrak = plan->requestedTracking && face->hasTrak;

  std::lock_guard<std::mutex> lock(cacheMutex());
  if (planCache().size() >= 256) planCache().clear();
  planCache()[key] = plan;
  return plan;
}

bool fontSupportsCapsFeature(const FontData& data, Script script, uint32_t feature) {
  Table gsubTable(data.gsub());
  if (gsubTable.u16(0) == 1) {
    LayoutTable gsub;
    gsub.init(data.gsub());
    std::vector<uint32_t> tags = scriptTags(script);
    unsigned scriptIndex = kNoIndex, index = kNoIndex;
    uint32_t chosen = 0;
    gsub.selectScript(tags.data(), static_cast<unsigned>(tags.size()), scriptIndex, chosen);
    return gsub.findFeature(scriptIndex, kNoIndex, feature, index);
  }
  // AAT: the `feat` table lists the case feature selectors (Blink SupportsAatFeature).
  Table feat(data.table(tagOf("feat")));
  if (Table(data.morx()).u16(0) < 2 || feat.u16(0) != 1) return false;
  unsigned type, selector;
  if (feature == tagOf("smcp")) type = 37, selector = 1;       // kLowerCaseType, small caps
  else if (feature == tagOf("c2sc")) type = 38, selector = 1;  // kUpperCaseType, small caps
  else if (feature == tagOf("pcap")) type = 37, selector = 2;  // petite caps
  else if (feature == tagOf("c2pc")) type = 38, selector = 2;
  else return false;  // Blink checks only the small and petite caps selectors
  unsigned n = feat.u16(4);
  for (unsigned i = 0; i < n; ++i) {
    size_t r = 12 + 12 * static_cast<size_t>(i);
    if (feat.u16(r) != type) continue;
    unsigned settings = feat.u16(r + 2);
    Table table = feat.sub(feat.u32(r + 4));
    for (unsigned k = 0; k < settings; ++k)
      if (table.u16(4 * static_cast<size_t>(k)) == selector) return true;
  }
  return false;
}

void shapeOpenType(const Font& font, const ShapeInput& input, const ShapeOptions& options, ShapeResult& out) {
  std::vector<uint32_t> rangeTags;
  for (const RangeFeature& f : input.rangeFeatures)
    if (std::find(rangeTags.begin(), rangeTags.end(), f.tag) == rangeTags.end()) rangeTags.push_back(f.tag);
  std::sort(rangeTags.begin(), rangeTags.end());
  std::shared_ptr<const Plan> planRef = planFor(font, options, rangeTags);
  const Plan& plan = *planRef;
  const Face& face = *plan.face;
  FontScale fs;
  fs.init(face, font);
  Buffer b;
  b.direction = plan.direction;
  b.script = options.script;
  b.preContext = input.preContext;
  b.postContext = input.postContext;
  b.beginningOfText = input.beginningOfText;
  b.endOfText = input.endOfText;
  size_t n = std::min(input.codepoints.size(), input.clusters.size());
  b.info.resize(n);
  for (size_t i = 0; i < n; ++i) {
    b.info[i].codepoint = input.codepoints[i];
    b.info[i].cluster = input.clusters[i];
  }
  b.enter();
  // hb_ot_shape_initialize_masks, hb_set_unicode_props, hb_form_clusters, hb_ensure_native_direction. No dotted
  // circle is inserted before a leading mark: Chrome measures a lone U+0301 as zero width.
  for (GlyphInfo& g : b.info) g.mask = plan.map.globalMask;
  setUnicodeProps(b);
  formClusters(b);
  ensureNativeDirection(b);
  plan.shaper->preprocessText(plan, b, fs);
  // hb_ot_substitute_default: mirroring (or rtlm) for RTL, vertical forms without `vert`, normalization.
  if (isBackward(plan.direction))
    for (GlyphInfo& g : b.info) {
      uint32_t m = unicode::bidiMirror(g.codepoint);
      if (m != g.codepoint && fs.hasGlyph(m)) g.codepoint = m;
      else g.mask |= plan.rtlmMask;
    }
  if (!isHorizontal(plan.direction) && !plan.hasVert)
    for (GlyphInfo& g : b.info) {
      uint32_t v = verticalCharFor(g.codepoint);
      if (v != g.codepoint && fs.hasGlyph(v)) g.codepoint = v;
    }
  Normalizer{plan, b, fs, *plan.shaper}.run();
  setupFractionMasks(plan, b);
  plan.shaper->setupMasks(plan, b, fs);
  for (const RangeFeature& f : input.rangeFeatures) {  // hb_ot_shape_setup_masks: features with a range
    unsigned shift = 0;
    uint32_t mask = plan.map.mask(f.tag, &shift);
    b.setMasks(f.value << shift, mask, f.start, f.end);
  }
  if (plan.fallbackMarkPositioning)
    for (GlyphInfo& g : b.info)
      if (g.generalCategory == gcOf(GeneralCategory::Mn)) g.combiningClass = recategorize(g.codepoint, g.combiningClass);
  for (GlyphInfo& g : b.info) g.codepoint = g.glyphIndex;
  // hb_ot_substitute_plan: GDEF glyph props (or synthesized classes), then GSUB.
  for (GlyphInfo& g : b.info) {
    g.glyphProps = face.gdef.glyphProps(g.codepoint);
    g.ligProps = 0;
  }
  if (plan.fallbackGlyphClasses) synthesizeGlyphClasses(b);
  applyLayout(0, plan, fs, b);
  position(plan, fs, b);
  hideDefaultIgnorables(fs, b);
  plan.shaper->postprocessGlyphs(plan, b, fs);
  propagateFlags(b);

  // Output in px; y down. The logically first glyph of each cluster carries the break flag: the first in
  // visual order for forward runs, the last for backward (reversed) ones.
  out.glyphs.clear();
  out.width = 0;
  bool backward = isBackward(plan.direction);
  bool horizontal = isHorizontal(plan.direction);
  const FontData& data = face.data();
  float pxPerUnit = font.scale();
  unsigned count = b.len();
  out.glyphs.reserve(count);
  for (unsigned i = 0; i < count; ++i) {
    const GlyphInfo& g = b.info[i];
    const GlyphPos& p = b.pos[i];
    ShapedGlyph s{static_cast<GlyphId>(g.codepoint & 0xFFFF), 0, gfx::Point(fs.toPx(p.xOffset), -fs.toPx(p.yOffset)),
                  g.cluster, false};
    s.advance = horizontal ? fs.toPx(p.xAdvance) : fs.toPx(-p.yAdvance);
    float hAdvance = static_cast<float>(data.advance(s.glyph)) * pxPerUnit;
    s.verticalAdvance = horizontal ? fs.toPx(fs.vAdvance(s.glyph)) : s.advance;
    s.verticalOrigin = gfx::Point(hAdvance / 2, static_cast<float>(data.verticalOriginY(s.glyph)) * pxPerUnit);
    bool clusterStart = backward ? (i + 1 == count || b.info[i + 1].cluster != g.cluster)
                                 : (i == 0 || b.info[i - 1].cluster != g.cluster);
    s.safeToBreakBefore = clusterStart && !(g.mask & kUnsafeToBreak);
    s.unsafeToConcat = (g.mask & kUnsafeToConcat) != 0;
    out.width += s.advance;
    out.glyphs.push_back(s);
  }
}

}  // namespace web::fonts::ot
