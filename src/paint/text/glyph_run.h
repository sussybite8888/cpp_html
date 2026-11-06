// The glyphs of one text fragment, positioned in the fragment's transform space and tagged with the font each one
// came from (paint-text internal).
#pragma once

#include <cstdint>
#include <vector>

#include "fonts/shaper.h"
#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "layout/fragment/physical_fragment.h"
#include "style/computed_style.h"

namespace web::paint::text {

struct PositionedGlyph {
  uint32_t fontIndex = 0;      // into GlyphRun::fonts
  fonts::GlyphId id = 0;
  gfx::Point pen;              // pen position on the baseline (before the shaper's glyph offset)
  gfx::Point pos;              // pen + the shaper's offset: where the outline's origin goes
  float advance = 0;
  uint32_t cluster = 0;        // absolute offset in InlineItemsData::textContent (or the hyphen's, past the end)
  bool isHyphen = false;
  bool upright = false;        // a VerticalUpright glyph: `pos` is in line space, the outline turned back to upright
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

// CSS Writing Modes 4 §7.1: a vertical line is painted in its rotated "line space" (x along the line, y across it, the
// glyph tops towards -y), so sideways glyphs, decorations and highlights need no change. A VerticalUpright glyph (shaper.h)
// is the exception: its outline stays upright, drawn through this transform from "upright space" (the page's axes, around
// the line space's origin) to line space.
inline gfx::AffineTransform lineFromUpright() { return {0, -1, 1, 0, 0, 0}; }
inline gfx::Point uprightFromLine(gfx::Point line) { return gfx::Point(-line.y, line.x); }

// CSS Writing Modes 4 §7.1 + UAX #50, as fonts::itemize splits a vertical line: whether `cp` stays upright in a vertical
// line of this style (false in horizontal text). text-orientation upright and sideways and the sideways-* writing modes
// fix the answer, mixed takes the character's Vertical_Orientation.
bool uprightInVerticalLine(const style::ComputedStyle&, uint32_t cp);

// Which font drew each glyph comes from the view's font runs (layout.md §10) and the synthesized small caps rule
// (shaper.h does not record it, see SmallCapsFonts in glyph_run.cpp). CSS Text 4 §6 hyphenation: a hyphenated fragment
// ends with the style's hyphenate-character, shaped here (the fragment's glyph range stops before it).
GlyphRun buildGlyphRun(const layout::PhysicalTextFragment&, float x, float baseline);

// The position (px from the fragment's pen start, visual order, rightwards) of the caret before text-content offset
// `offset` of the fragment; ligatures split per grapheme (shaper.h positionForOffset).
float caretXForOffset(const GlyphRun&, uint32_t offset);

}  // namespace web::paint::text
