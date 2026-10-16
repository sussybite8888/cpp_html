// Text shaping: code points -> positioned glyphs.
//
// shape() takes one run of text in a single font, script and direction and
// returns a ShapeResult: glyph ids, advances, offsets, and the cluster map
// from glyphs back to UTF-16 code unit offsets (needed for line breaking,
// selection, caret placement and the layout JSON's text fragments).
//
// Implementation (fonts/shaping/):
//   * OpenType: GSUB (lookup types 1-8 incl. chained contexts and extension),
//     GPOS (1-9: single/pair adjustment, cursive, mark-to-base/ligature/mark,
//     contexts), GDEF classes and mark attachment, feature selection per
//     script/language with CSS font-feature-settings and font-variant-*
//     mapped to feature tags (liga, clig, dlig, hlig, calt, kern, smcp, c2sc,
//     pnum, tnum, onum, lnum, frac, afrc, ordn, zero, jp78, ..., vert/vrt2 for
//     vertical, locl).
//   * Script shapers: Arabic joining (init/medi/fina/isol + rlig/calt), Hebrew,
//     Indic syllable reordering (Devanagari and friends per the USE/Indic
//     shaping models), Thai/Lao, Khmer, Myanmar, Hangul jamo composition.
//   * AAT: morx (rearrangement, contextual, ligature, noncontextual,
//     insertion subtables) and kerx/kern, because Apple system fonts (SF,
//     Helvetica, Times, Apple Color Emoji) ship AAT tables that Chrome/CoreText
//     consult. GSUB/GPOS are preferred when present; AAT otherwise.
//   * Emoji: ZWJ sequences, variation selectors (FE0E/FE0F), skin tone
//     modifiers, keycaps and flags map to color glyphs via cmap 14 + ligatures.
//   * Letter-spacing/word-spacing are applied by layout after shaping
//     (CSS Text 3 says spacing is added between typographic character units).
#pragma once

#include <vector>

#include "base/string.h"
#include "fonts/font.h"
#include "generated/unicode/ucd_tables.h"

namespace web::fonts {

struct Feature {
  uint32_t tag;
  uint32_t value;
};

enum class TextDirection : uint8_t { Ltr, Rtl };
enum class TextOrientation : uint8_t { Horizontal, VerticalUpright, VerticalSideways };

struct ShapeOptions {
  TextDirection direction = TextDirection::Ltr;
  TextOrientation orientation = TextOrientation::Horizontal;
  unicode::Script script = unicode::Script::Common;
  String language;
  std::vector<Feature> features;  // font-feature-settings + variant features
  bool kerning = true;            // font-kerning
  bool ligatures = true;          // font-variant-ligatures != none
  bool smallCaps = false;         // synthesized when the font lacks smcp
};

struct ShapedGlyph {
  GlyphId glyph;
  float advance;          // px along the inline axis (after shaping)
  gfx::Point offset;      // px offset of the glyph origin
  uint32_t cluster;       // code unit index in the run's text of the cluster start
  bool safeToBreakBefore; // no ligature/kerning crosses this boundary
};

struct ShapeResult {
  std::vector<ShapedGlyph> glyphs;  // in visual order (RTL runs reversed)
  RefPtr<Font> font;
  float width = 0;                  // sum of advances
  size_t textStart = 0, textEnd = 0;  // code unit range shaped
  TextDirection direction = TextDirection::Ltr;

  // Position (px from run start) of the caret before code unit `offset`.
  float positionForOffset(size_t offset) const;
  // Code unit offset for an inline position (for hit testing); snaps to
  // cluster boundaries.
  size_t offsetForPosition(float x) const;
  // Code unit offsets where the run may be broken without reshaping.
  std::vector<size_t> safeBreakOffsets() const;
};

// Shapes text[start,end) with `font`. The run must not span bidi direction or
// script changes (callers itemize first; see itemize()).
ShapeResult shape(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options);

struct Run {
  size_t start, end;
  unicode::Script script;
  TextDirection direction;
  RefPtr<Font> font;  // from FontList::fontForCodePoint
};
// Splits text into runs of uniform font, script and direction given bidi
// levels (unicode::resolveLevels) and the font list.
std::vector<Run> itemize(StringView text, const std::vector<uint8_t>& bidiLevels, FontList& fonts);

}  // namespace web::fonts
