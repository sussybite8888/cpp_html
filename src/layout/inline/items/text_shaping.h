// Shaping of inline text (Blink's InlineNode::ShapeText, InlineItemSegments::ShapeText and ShapeResultSpacing): runs of
// one script, emoji presentation and orientation, font fallback inside them through fonts::itemize, one ShapeResult
// holding them all, letter- and word-spacing (CSS Text 3 §8) and text-autospace (CSS Text 4 §4.3), and a process-wide
// cache so a rebuilt InlineItemsData does not shape unchanged text again.
#pragma once

#include <memory>

#include "layout/inline/inline_item.h"

namespace web::layout {

struct ShapedText {
  std::shared_ptr<const fonts::ShapeResult> result;
  std::shared_ptr<const GlyphFontRuns> fontRuns;  // null when the result uses one font
};

// Script runs of the whole text content (Blink's RunSegmenter over InlineNodeData::text_content). Latin-1 text has
// none: it is all Latin, without looking at it, as Blink treats 8-bit text.
void computeScriptSegments(InlineItemsData&, fonts::FontList& blockFonts);

// text[start, end) in one style and direction, with the whole text as shaping context (none before it if `startsLine`).
ShapedText shapeTextRange(const InlineItemsData&, const style::ComputedStyle&, gfx::TextDirection, uint32_t start,
                          uint32_t end, bool startsLine = false);

// Glyphs [startGlyph, endGlyph) as a view of `shaped`; `startOffsetX` follows from the advances before them.
ShapeResultView viewOf(const ShapedText&, uint32_t startGlyph, uint32_t endGlyph);
// The glyphs of text range [start, end) of `shaped`, whose clusters are monotonic per direction.
std::pair<uint32_t, uint32_t> glyphRangeFor(const fonts::ShapeResult&, uint32_t start, uint32_t end);

// Used letter-spacing and word-spacing of a style in px: percentages resolve against the font size (Chrome 156).
float usedLetterSpacing(const style::ComputedStyle&);
float usedWordSpacing(const style::ComputedStyle&);

// The items' shape results: runs of adjacent text items with the same font, direction and no box edge in between are
// shaped together, so kerning and ligatures cross inline boxes (CSS Text 3 §7.3 boundary shaping), then split.
void shapeItems(InlineItemsData&);

// Tabs: U+0009 at inline position `position` from the line start (Blink's Font::TabWidth and CSS Text 3 §4.2).
ShapedText shapeTabs(const style::ComputedStyle&, const style::ComputedStyle& lineStyle, gfx::TextDirection,
                     uint32_t start,
                     uint32_t length, float position);

// A hyphen or other generated string in the style's fonts (CSS Text 3 §5.3 hyphenate-character).
ShapedText shapeGeneratedText(const style::ComputedStyle&, gfx::TextDirection, StringView text);

// Blink's ListMarker::WidthOfSymbol: disc, circle and square scale with the ascent, disclosure triangles with the size.
float symbolMarkerWidth(const style::ComputedStyle&);
// What an inside symbol marker takes on the line, as measured in Chrome 156 for sizes from 10 to 50px and several
// fonts: the symbol with margins of -1px and 1em, a disclosure triangle with a margin of 0.4em after it.
float symbolMarkerAdvance(const style::ComputedStyle&);

// Empties the shape cache (tests).
void clearInlineShapeCache();

}  // namespace web::layout
