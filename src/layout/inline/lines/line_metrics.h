// Font and line metrics of inline layout (CSS 2.1 §10.8, CSS Inline 3 §2-§3, CSS Writing Modes 4 §4): the baseline a
// line aligns on, the ascent and descent a style gives an inline box, leading, and what `vertical-align` asks for.
// Owned by layout-inline-lines.
#pragma once

#include <optional>

#include "layout/layout_types.h"
#include "style/computed_style.h"

namespace web::layout {

// CSS Writing Modes 4 §4.2: horizontal text and sideways runs align on the alphabetic baseline, upright and mixed
// vertical text on the central one (Blink's ComputedStyle::GetFontBaseline).
enum class FontBaseline : uint8_t { Alphabetic, Central };

// FontHeight::unite is a maximum, so the smallest value stands for "no metrics yet" (Blink's FontHeight::Empty()).
// A quirks-mode inline box without text keeps that state and adds nothing to the line (HTML quirks "line height").
inline FontHeight emptyFontHeight() { return {LayoutUnit::min(), LayoutUnit::min()}; }
inline bool isEmptyFontHeight(const FontHeight& h) { return h.ascent == LayoutUnit::min(); }
// Moves what the metrics describe `delta` towards line-under.
inline void moveFontHeight(FontHeight& h, LayoutUnit delta) {
  h.ascent -= delta;
  h.descent += delta;
}
inline void addLeading(FontHeight& h, const FontHeight& leading) {
  h.ascent += leading.ascent;
  h.descent += leading.descent;
}

// The primary font of a style, null when the machine has no font at all.
const fonts::Font* primaryFontOf(const style::ComputedStyle&);
FontBaseline fontBaselineOf(const style::ComputedStyle&);
// Ascent and descent of a font on a baseline, in whole pixels as text boxes have them (Blink's
// FontMetrics::GetFontHeight).
FontHeight fontHeightOf(const fonts::Font&, FontBaseline);
// The same without rounding the central baseline to whole pixels (Blink's FixedAscent and FixedDescent).
LayoutUnit fixedAscentOf(const fonts::Font&, FontBaseline);
LayoutUnit fixedDescentOf(const fonts::Font&, FontBaseline);
LayoutUnit fixedLineSpacingOf(const fonts::Font&);
// CSS 2.1 §10.8.1 half-leading, flooring the line-over half as Blink's CalculateLeadingSpace does.
FontHeight leadingSpaceFor(LayoutUnit lineHeight, const FontHeight& current);
inline LayoutUnit fontSizeAsFixed(const style::ComputedStyle& s) { return LayoutUnit::fromFloatRound(
    s.computedFontSize()); }

// CSS Inline 3 §3.2 / CSS 2.1 §10.8.1 vertical-align. Blink's EVerticalAlign, recovered from the alignment-baseline and
// baseline-shift pair the property expands to (css/properties/fonts_text_parsers.cpp).
enum class VerticalAlign : uint8_t { Baseline, Sub, Super, TextTop, TextBottom, Middle, BaselineMiddle, Top, Bottom,
    Length };
VerticalAlign verticalAlignOf(const style::ComputedStyle&);
// The <length-percentage> of VerticalAlign::Length; percentages against `percentBase`.
LayoutUnit verticalAlignLength(const style::ComputedStyle&, LayoutUnit percentBase);
bool verticalAlignHasPercent(const style::ComputedStyle&);

// The side a line's ascent grows towards, in the block's writing mode: block-end only in vertical-lr, where lines keep
// their over side on the right while the block flow runs left to right (CSS Writing Modes 4 §6.3).
inline bool isFlippedLines(WritingMode mode) { return mode == WritingMode::VerticalLr; }
// Writing mode of the logical coordinates inside a line box: line-left is inline 0, line-over is block 0.
inline WritingMode lineWritingMode(WritingMode mode) {
  return mode == WritingMode::VerticalLr ? WritingMode::VerticalRl : mode;
}
// Physical sides from line-relative ones.
PhysicalBoxStrut lineToPhysical(WritingMode, LayoutUnit lineLeft, LayoutUnit lineRight, LayoutUnit lineOver,
                                LayoutUnit lineUnder);

}  // namespace web::layout
