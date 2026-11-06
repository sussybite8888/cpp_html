// The glyphs of one text fragment, positioned in the fragment's transform space and tagged with the font each one
// came from (paint-text internal).
#pragma once

#include <cstdint>
#include <vector>

#include "fonts/shaper.h"
#include "gfx/geometry.h"
#include "layout/fragment/physical_fragment.h"

namespace web::paint::text {

struct PositionedGlyph {
  uint32_t fontIndex = 0;      // into GlyphRun::fonts
  fonts::GlyphId id = 0;
  gfx::Point pen;              // pen position on the baseline (before the shaper's glyph offset)
  gfx::Point pos;              // pen + the shaper's offset: where the outline's origin goes
  float advance = 0;
  uint32_t cluster = 0;        // absolute offset in InlineItemsData::textContent (or the hyphen's, past the end)
  bool isHyphen = false;
};

struct GlyphRun {
  std::vector<RefPtr<fonts::Font>> fonts;
  std::vector<PositionedGlyph> glyphs;   // visual order
  float x = 0, baseline = 0, width = 0;  // pen start, baseline y and the sum of the advances
  const fonts::ShapeResult* result = nullptr;
  float startOffsetX = 0;                // the view's offset inside the shape result (for positionForOffset)
  bool empty() const { return glyphs.empty(); }
  const fonts::Font& font(const PositionedGlyph& g) const { return *fonts[g.fontIndex]; }
};

// CSS Fonts 4 §5 font fallback keeps every font of a text item in one fonts::ShapeResult without recording which
// glyph came from which font (layout.md §10), so a result with `extraFonts` is re-itemized exactly as layout did
// (fonts::itemize over the item's text) and the glyph clusters map back to the runs' fonts. Single-font results
// (the common case) need no such work. CSS Text 4 §6 hyphenation: a hyphenated fragment ends with the
// style's hyphenate-character, shaped here (the fragment's glyph range stops before it).
GlyphRun buildGlyphRun(const layout::PhysicalTextFragment&, float x, float baseline);

// The position (px from the fragment's pen start, visual order, rightwards) of the caret before text-content offset
// `offset` of the fragment; ligatures split per grapheme (shaper.h positionForOffset).
float caretXForOffset(const GlyphRun&, uint32_t offset);

}  // namespace web::paint::text
