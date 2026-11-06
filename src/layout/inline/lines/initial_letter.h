// CSS Inline 3 §5 `initial-letter` on ::first-letter. Chrome's letter box is taken off the line and placed by itself, so
// what is here is the measures it needs (Blink's ComputeInitialLetterFont and initial_letter_utils). Owned by
// layout-inline-lines.
#pragma once

#include <memory>
#include <optional>

#include "layout/inline/inline_item.h"
#include "layout/inline/lines/line_metrics.h"

namespace web::layout {

struct InitialLetter {
  const LayoutObject* box = nullptr;  // the ::first-letter inline box
  const InlineItem* textItem = nullptr;
  std::shared_ptr<const style::ComputedStyle> scaledStyle;  // what its glyphs are shaped with
  ShapeResultView shape;
  float size = 0;                  // the initial-letter size, in lines
  float sink = 0;                  // the line whose baseline it sits on
  LayoutUnit lineHeight;           // of the paragraph
  LayoutUnit capHeight;            // of the scaled font
  FontHeight scaledMetrics;        // alphabetic ascent and descent of the scaled font: where the painter puts the baseline
  LayoutUnit ownFontHeight;        // of the box's own font: the height Chrome gives the text box
  LayoutUnit inkInlineSize;        // CSS Inline 3 §5.5: the ink of the glyphs is what lines wrap around
  LayoutUnit inkShift;             // of the text from the box's content edge: the glyph's side bearing goes outside
  LayoutUnit measuredInlineSize;   // what the line breaker measures for the box and the unscaled text in it
  LayoutUnit boxInlineSize;        // what lines leave free: the ink, with the margins, borders and padding on the line
  LayoutUnit marginLineLeft, marginLineOver, marginLineUnder;
  LayoutUnit borderPaddingLineLeft, borderPaddingLineRight, borderPaddingLineOver, borderPaddingLineUnder;
  PhysicalBoxStrut borders, padding;
  bool placed = false, onThisLine = false;
  LayoutUnit lineLeftOffset, lineRightOffset;    // of the opportunity it went in
  std::optional<LayoutUnit> exclusionBlockEnd;   // lines above this are beside it

  // How far below the first line's baseline the letter's baseline is: size - 1 lines (CSS Inline 3 §5.3), and its margin.
  LayoutUnit sunkenBlockSize() const { return LayoutUnit(lineHeight.toFloat() * (size - 1)) + marginLineOver; }
  // How far below its baseline the letter's box reaches, margin included: lines above that are beside it.
  LayoutUnit belowBaseline() const { return borderPaddingLineUnder + marginLineUnder; }
  // How far the line goes down for a letter raised above the line it sinks to.
  LayoutUnit linePush() const { return size > sink ? LayoutUnit(lineHeight.toFloat() * (size - sink)) : LayoutUnit(); }
};

// The initial letter of the formatting context: its first text must be inside a ::first-letter box with `initial-letter`.
// A float or out-of-flow ::first-letter is a block and has none (Blink's IsInitialLetterBox).
std::optional<InitialLetter> findInitialLetter(const InlineItemsData&, const style::ComputedStyle& paragraph,
                                               LayoutUnit percentBase);

}  // namespace web::layout
