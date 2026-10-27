// Text shaping: code points -> positioned glyphs.
//
// shape() takes one run of text in a single font, script and direction and
// returns a ShapeResult: glyph ids, advances, offsets, and the cluster map
// from glyphs back to UTF-16 code unit offsets (needed for line breaking,
// selection, caret placement and the layout JSON's text fragments).
//
// Reference behaviour: HarfBuzz at the version vendored in Chrome 155 (Chrome
// shapes with HarfBuzz on macOS, not CoreText; ARCHITECTURE.md §11 "Shaping").
// Oracles: Chrome's canvas measureText and DOM Range geometry
// (tests/probes/shaping-ot/), and `hb-shape` glyph output when it exists.
//
// Implementation (fonts/shaping/):
//   * OpenType (ot_layout.h, ot_gsub.cpp, ot_gpos.cpp, ot_shape.cpp): GDEF
//     glyph classes, mark attachment classes and mark glyph sets; GSUB 1-8
//     (single, multiple, alternate, ligature, context, chained context,
//     extension, reverse chaining); GPOS 1-9 (single, pair with glyph and
//     class pairs, cursive, mark-to-base/ligature/mark, contexts, extension;
//     device tables ignored, VariationIndex deltas from the GDEF
//     ItemVariationStore); FeatureVariations; script/language system
//     selection; HarfBuzz's feature map (stages, mask bits, global and
//     per-range features) and its default shaper pipeline (normalization,
//     fallback spaces and mark positioning, mark zeroing, default ignorables).
//   * CSS -> features: shapeOptionsFor() below (ot_features.cpp).
//   * Script shapers: complexShaperFor(script) (shaping/complex/, owned by
//     shaping-complex). A ComplexShaper that also derives from
//     ot::ShaperHooks (ot_layout.h) drives the pipeline's per-shaper steps
//     (features, pauses, normalization, masks, mark zeroing); otherwise the
//     default shaper runs.
//   * AAT: morx/kerx/kern/trak (shaping/aat/, reached through shapeWithAAT()
//     and, for kerx/kern/trak on the OpenType path, its positioning helpers).
//   * Emoji: the emoji presentation scanner (shaping/emoji.h) segments ZWJ
//     sequences, modifiers, flags, keycaps, tags and VS15/VS16 for font
//     selection; cmap 14 variation sequences and the font's ligatures form
//     the glyphs.
//   * Letter-spacing/word-spacing are applied by layout after shaping
//     (CSS Text 3 says spacing is added between typographic character units);
//     ShapeOptions::letterSpacing only turns the optional ligatures off.
//
// Plan selection (HarfBuzz hb_ot_shape_planner_t, which Chrome runs; do not use
// CoreText's own preferences):
//   substitution:  `morx` is applied (shapeWithAAT) whenever the font has a
//                  usable morx, in horizontal text, and in vertical text only
//                  when the font has no GSUB (_hb_apply_morx). GSUB is then
//                  ignored even when it lists the script: Chrome measures
//                  Arial Hebrew, Apple SD Gothic Neo and Lucida Grande with
//                  morx (tests/probes/shaping-aat/). Otherwise GSUB applies;
//                  a font with neither maps code points through cmap only.
//   positioning:   `kerx` is applied when present unless GSUB and GPOS are
//                  both applied; otherwise GPOS. When GPOS was not applied or
//                  has no `kern` feature for the script, `kerx` (if present)
//                  or else the legacy `kern` table (shapers with fallback
//                  positioning only) is applied as well.
//   tracking:      `trak` is applied for track 0 at the font size in CSS px
//                  when the font has both `trak` and `STAT` (HarfBuzz 11+),
//                  as Chrome does for SF and New York; it can be turned off
//                  with the `trak` feature.
//   kerning:       on by default (`font-kerning: auto` kerns on macOS);
//                  `none` disables kern/kerx/GPOS kern, `normal` forces it.
//
// Output rules (every consumer relies on them):
//   * `ShapedGlyph::cluster` is an absolute UTF-16 index into the `text`
//     argument of shape() (not relative to `start`).
//   * Glyphs are in visual order. Clusters are monotonic per direction:
//     non-decreasing left to right for LTR runs and non-increasing for RTL
//     runs (an RTL run's glyph vector is reversed logical order).
//   * Advances are unrounded floats in px (subpixel positioning): HarfBuzz
//     16.16 positions divided by 65536, as Blink's HarfBuzzPositionToFloat.
//   * `positionForOffset` / `offsetForPosition` split the advance of a
//     ligature (one glyph covering several grapheme clusters) evenly over the
//     grapheme clusters it covers, as Blink does, so carets and hit tests
//     inside "fi" and similar ligatures resolve to per-cluster positions.
//     Positions are measured from the left edge of the run in visual order.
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
  // font-variant-caps: which synthesis applies when the font lacks the feature (Blink OpenTypeCapsSupport):
  // small-caps / petite-caps synthesize lowercase, all-* both cases, unicase uppercase.
  FontVariantCaps caps = FontVariantCaps::Normal;
  // Non-zero letter-spacing: Blink disables liga, clig, calt, dlig and hlig (before the author's settings).
  bool letterSpacing = false;
  // How many trailing `features` entries come from font-feature-settings (they stay last).
  uint32_t authorFeatureCount = 0;
  // `text-spacing-trim: normal` (Chrome's default; Blink HanKerning): fullwidth punctuation next to other
  // punctuation is set half-width with `halt`/`vhal`. False for `space-all` (and for plain HarfBuzz output).
  bool textSpacingTrim = true;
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
  // Grapheme boundaries inside a multi-code-unit cluster: bit k (1 <= k < 32) is set when offset `cluster + k`
  // starts another grapheme cluster (ligature caret split). Set on every glyph of the cluster.
  uint32_t graphemeStarts = 0;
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
  // Position (px from run start) of the caret before code unit `offset`, measured from the left edge of
  // the run in visual order (an RTL run's logical start is at `width`); ligatures split per grapheme.
  float positionForOffset(size_t offset) const;
  // Code unit offset for an inline position (for hit testing); snaps to the
  // nearer grapheme boundary (cluster boundaries, ligatures split evenly).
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
//
// Segmentation follows Blink's RunSegmenter: ScriptRunIterator (Script_Extensions,
// paired brackets keep their opening bracket's script, Common/Inherited join the
// surrounding run; an all-Common run stays Common), OrientationIterator (UAX #50
// Vertical_Orientation for text-orientation: mixed), SymbolsIterator (emoji vs.
// text presentation, emoji.h) and SmallCapsIterator; bidi level changes split
// runs too. Each segment starts a font fallback run (FontList::beginRun) and
// every grapheme cluster takes FontList::fontForCluster with the segment's
// script, presentation and locale.
std::vector<Run> itemize(StringView text, const std::vector<uint8_t>& levels, FontList& fonts, const ItemizeOptions& options);

// Blink's CachingWordShapeIterator word segmentation. Canvas text (measureText, fillText) is shaped one word at
// a time whenever the font description asks for no typesetting features (the default: font-kerning auto,
// ligatures not explicitly enabled, text-rendering auto, font-variant-caps normal), so kerning and ligatures
// never cross a space there: every space and tab is a word of its own and, in text with characters beyond
// Latin-1, each CJK ideograph or symbol (emoji included, with its joiners, modifiers and selectors) too.
// Returns [start, end) code-unit ranges covering `text`. (With explicit features Blink shapes the whole run
// when the primary font's lookups mention the space glyph; callers then shape the run whole.)
std::vector<std::pair<size_t, size_t>> wordShapingRanges(StringView text);

}  // namespace web::fonts
