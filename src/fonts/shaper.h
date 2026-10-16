// Text shaping: code points -> positioned glyphs.
//
// shape() takes one run of text in a single font, script and direction and
// returns a ShapeResult: glyph ids, advances, offsets, and the cluster map
// from glyphs back to UTF-16 code unit offsets (needed for line breaking,
// selection, caret placement and the layout JSON's text fragments).
//
// Reference behaviour: HarfBuzz at the version vendored in Chrome 155 (Chrome
// shapes with HarfBuzz on macOS, not CoreText; ARCHITECTURE.md §11 "Shaping").
//
// Implementation (fonts/shaping/):
//   * OpenType: GSUB (lookup types 1-8 incl. chained contexts and extension),
//     GPOS (1-9: single/pair adjustment, cursive, mark-to-base/ligature/mark,
//     contexts), GDEF classes and mark attachment, feature selection per
//     script/language with CSS font-feature-settings and font-variant-*
//     mapped to feature tags (liga, clig, dlig, hlig, calt, kern, smcp, c2sc,
//     pnum, tnum, onum, lnum, frac, afrc, ordn, zero, jp78, ..., vert for
//     vertical, locl). shapeOptionsFor() below is that mapping.
//   * Script shapers: Arabic joining (init/medi/fina/isol + rlig/calt), Hebrew,
//     Indic syllable reordering (Devanagari and friends per the USE/Indic
//     shaping models), Thai/Lao, Khmer, Myanmar, Hangul jamo composition
//     (shaping/complex/, reached through complexShaperFor(script)).
//   * AAT: morx (rearrangement, contextual, ligature, noncontextual,
//     insertion subtables) and kerx/kern, because Apple system fonts (SF,
//     Helvetica, Times, Apple Color Emoji) ship AAT tables (shaping/aat/,
//     reached through shapeWithAAT()).
//   * Emoji: ZWJ sequences, variation selectors (FE0E/FE0F), skin tone
//     modifiers, keycaps and flags map to color glyphs via cmap 14 + ligatures.
//   * Letter-spacing/word-spacing are applied by layout after shaping
//     (CSS Text 3 says spacing is added between typographic character units).
//
// Plan selection (HarfBuzz hb-ot-shape planner, copied here as the rule the
// implementers follow; do not use CoreText's own preferences):
//   substitution:  `morx` is applied (shapeWithAAT) unless the font's GSUB
//                  table has the shaped script (or its DFLT); when GSUB has the
//                  script, GSUB is applied and `morx` is ignored. A font with
//                  neither falls back to cmap + advances.
//   positioning:   GPOS is applied when present. `kerx` is applied only when
//                  GPOS is not applied (a font with both GSUB and GPOS uses
//                  GPOS). When neither GPOS kerning nor `kerx` applies, the
//                  legacy `kern` table is used; otherwise cmap + hmtx only.
//   tracking:      `trak` is applied only when requested through the `trak`
//                  feature; Chrome never requests it, so SF text is not
//                  tracked.
//   kerning:       on by default (`font-kerning: auto` kerns on macOS);
//                  `none` disables kern/kerx/GPOS kern, `normal` forces it.
//
// Output rules (every consumer relies on them):
//   * `ShapedGlyph::cluster` is an absolute UTF-16 index into the `text`
//     argument of shape() (not relative to `start`).
//   * Glyphs are in visual order. Clusters are monotonic per direction:
//     non-decreasing left to right for LTR runs and non-increasing for RTL
//     runs (an RTL run's glyph vector is reversed logical order).
//   * Advances are unrounded floats in px (subpixel positioning).
//   * `positionForOffset` / `offsetForPosition` split the advance of a
//     ligature (one glyph covering several grapheme clusters) evenly over the
//     grapheme clusters it covers, as Blink does, so carets and hit tests
//     inside "fi" and similar ligatures resolve to per-cluster positions.
//   * `safeToBreakBefore` is HarfBuzz's inverse of HB_GLYPH_FLAG_UNSAFE_TO_BREAK
//     (a line break before this glyph needs no reshaping); `unsafeToConcat`
//     is HB_GLYPH_FLAG_UNSAFE_TO_CONCAT (two separately shaped runs joined at
//     this glyph must be reshaped as one).
#pragma once

#include <vector>

#include "base/string.h"
#include "fonts/font.h"
#include "fonts/font_database.h"
#include "generated/unicode/ucd_tables.h"
#include "gfx/writing_mode.h"

namespace web::fonts {

// Orientation of a shaped run's glyphs on the page. VerticalUpright runs use
// vertical metrics (`vert`, vmtx/VORG) and stay upright in a vertical line;
// VerticalRotated runs are shaped horizontally and rotated 90 degrees
// clockwise by paint (sideways text in vertical writing modes). Replaces the
// old fonts::TextOrientation.
enum class GlyphOrientation : uint8_t { Horizontal, VerticalUpright, VerticalRotated };

struct ShapeOptions {
  gfx::TextDirection direction = gfx::TextDirection::Ltr;
  GlyphOrientation orientation = GlyphOrientation::Horizontal;
  unicode::Script script = unicode::Script::Common;
  String language;
  std::vector<Feature> features;  // font-feature-settings + variant features (later entries win)
  bool kerning = true;            // font-kerning != none
  bool ligatures = true;          // font-variant-ligatures common != disabled
  bool smallCaps = false;         // synthesized when the font lacks smcp
};

// The one mapping from a FontDescription to shaping options, used by layout
// and canvas2d: font-feature-settings, every font-variant-* (caps, numeric,
// east-asian, alternates, position, ligatures), font-kerning and orientation
// become OpenType features in that order, so author feature settings win.
ShapeOptions shapeOptionsFor(const FontDescription& description, unicode::Script script, gfx::TextDirection direction,
                             GlyphOrientation orientation);

struct ShapedGlyph {
  GlyphId glyph;
  float advance;          // px along the inline axis (after shaping)
  gfx::Point offset;      // px offset of the glyph origin
  uint32_t cluster;       // absolute UTF-16 index in the shaped text of the cluster start
  bool safeToBreakBefore; // no ligature/kerning crosses this boundary
  float verticalAdvance = 0;       // px along the block axis (vmtx, else ascent + descent)
  gfx::Point verticalOrigin;       // px from the horizontal origin to the vertical origin (VORG/vmtx)
  bool unsafeToConcat = false;     // reshaping is required when joining runs at this glyph
};

struct ShapeResult {
  std::vector<ShapedGlyph> glyphs;  // in visual order (RTL runs reversed)
  RefPtr<Font> font;
  // Fonts of other runs concatenated into this result by the caller (layout
  // joins per-font results into one text item); `font` is the first.
  std::vector<RefPtr<Font>> extraFonts;
  float width = 0;                  // sum of advances
  size_t textStart = 0, textEnd = 0;  // code unit range shaped
  gfx::TextDirection direction = gfx::TextDirection::Ltr;

  // Every distinct font of the result, `font` first. Fallback fonts
  // contribute their metrics to `line-height: normal` (ARCHITECTURE.md §11).
  std::vector<RefPtr<Font>> usedFonts() const;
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

struct ItemizeOptions {
  bool vertical = false;  // vertical writing mode
  gfx::TextOrientation textOrientation = gfx::TextOrientation::Mixed;  // CSS mixed | upright | sideways
  bool smallCaps = false;  // split runs for synthesized small caps
  FontVariantEmoji emoji = FontVariantEmoji::Normal;
  String locale;
};

struct Run {
  size_t start, end;
  unicode::Script script;
  gfx::TextDirection direction;
  GlyphOrientation orientation;
  RefPtr<Font> font;  // from FontList::fontForCluster
};
// Splits text into runs of uniform font, script, direction and orientation
// given bidi levels (unicode::resolveLevels) and the font list. Script runs
// follow UAX #24 with Common/Inherited resolved to the surrounding script;
// grapheme clusters are kept in one font.
std::vector<Run> itemize(StringView text, const std::vector<uint8_t>& levels, FontList& fonts, const ItemizeOptions& options);

}  // namespace web::fonts
