// Logical layout geometry and writing-mode helpers (docs/design/layout.md §4, CSS Writing Modes 4 §6). Algorithms
// compute in the logical coordinates of the box's own writing mode; BoxFragmentBuilder converts to physical.
// Header-only. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <optional>

#include "gfx/writing_mode.h"
#include "layout/geometry/physical.h"

namespace web::layout {

using gfx::TextDirection;
using gfx::TextOrientation;
using gfx::WritingMode;

// Writing mode + inline base direction of a box (CSS Writing Modes 4 §2-§3).
struct WritingDirectionMode {
  WritingMode mode = WritingMode::HorizontalTb;
  TextDirection direction = TextDirection::Ltr;
  constexpr WritingDirectionMode() = default;
  constexpr WritingDirectionMode(WritingMode m, TextDirection d) : mode(m), direction(d) {}
  // Converts style::WritingDirectionMode (fields writingMode/direction) without including style headers.
  template <class S, class = decltype(S::writingMode)>
  constexpr WritingDirectionMode(const S& s) : mode(s.writingMode), direction(s.direction) {}  // NOLINT
  constexpr bool isHorizontal() const { return gfx::isHorizontal(mode); }
  // Block flow runs right to left (vertical-rl, sideways-rl).
  constexpr bool isFlippedBlocks() const { return mode == WritingMode::VerticalRl || mode == WritingMode::SidewaysRl; }
  // Line-over is physical left (Blink's IsFlippedLinesWritingMode).
  constexpr bool isFlippedLines() const { return mode == WritingMode::VerticalLr; }
  constexpr bool isLtr() const { return direction == TextDirection::Ltr; }
  // Inline axis runs bottom-to-top physically (CSS Writing Modes 4 §6.4: sideways-lr ltr, other verticals rtl).
  constexpr bool isInlineReversedPhysically() const {
    return mode == WritingMode::SidewaysLr ? isLtr() : (!isHorizontal() && !isLtr());
  }
  constexpr bool operator==(const WritingDirectionMode&) const = default;
};

struct LogicalSize {
  LayoutUnit inlineSize, blockSize;
  constexpr bool operator==(const LogicalSize&) const = default;
};

struct LogicalOffset {
  LayoutUnit inlineOffset, blockOffset;
  constexpr bool operator==(const LogicalOffset&) const = default;
  LogicalOffset operator+(const LogicalOffset& o) const {
    return {inlineOffset + o.inlineOffset, blockOffset + o.blockOffset};
  }
  LogicalOffset operator-(const LogicalOffset& o) const {
    return {inlineOffset - o.inlineOffset, blockOffset - o.blockOffset};
  }
  LogicalOffset& operator+=(const LogicalOffset& o) { return *this = *this + o; }
};

struct LogicalRect {
  LogicalOffset offset;
  LogicalSize size;
  constexpr bool operator==(const LogicalRect&) const = default;
  LayoutUnit inlineEndOffset() const { return offset.inlineOffset + size.inlineSize; }
  LayoutUnit blockEndOffset() const { return offset.blockOffset + size.blockSize; }
};

struct BoxStrut {
  LayoutUnit inlineStart, inlineEnd, blockStart, blockEnd;
  constexpr bool operator==(const BoxStrut&) const = default;
  LayoutUnit inlineSum() const { return inlineStart + inlineEnd; }
  LayoutUnit blockSum() const { return blockStart + blockEnd; }
  LogicalOffset startOffset() const { return {inlineStart, blockStart}; }
  // Line-left and line-right (CSS Writing Modes 4 §6.2): the inline axis with the direction taken out.
  LayoutUnit lineLeft(TextDirection d) const { return d == TextDirection::Ltr ? inlineStart : inlineEnd; }
  LayoutUnit lineRight(TextDirection d) const { return d == TextDirection::Ltr ? inlineEnd : inlineStart; }
  BoxStrut operator+(const BoxStrut& o) const {
    return {inlineStart + o.inlineStart, inlineEnd + o.inlineEnd, blockStart + o.blockStart, blockEnd + o.blockEnd};
  }
  BoxStrut& operator+=(const BoxStrut& o) { return *this = *this + o; }
  // CSS Writing Modes 4 §6.4 abstract-to-physical mapping.
  PhysicalBoxStrut toPhysical(WritingDirectionMode wd) const {
    PhysicalBoxStrut p;
    const bool reversed = wd.isInlineReversedPhysically();
    if (wd.isHorizontal()) {
      p.top = blockStart; p.bottom = blockEnd;
      p.left = wd.isLtr() ? inlineStart : inlineEnd; p.right = wd.isLtr() ? inlineEnd : inlineStart;
      return p;
    }
    p.top = reversed ? inlineEnd : inlineStart; p.bottom = reversed ? inlineStart : inlineEnd;
    p.left = wd.isFlippedBlocks() ? blockEnd : blockStart;
    p.right = wd.isFlippedBlocks() ? blockStart : blockEnd;
    return p;
  }
};

inline BoxStrut PhysicalBoxStrut::toLogical(WritingDirectionMode wd) const {
  BoxStrut s;
  if (wd.isHorizontal()) {
    s.blockStart = top; s.blockEnd = bottom;
    s.inlineStart = wd.isLtr() ? left : right; s.inlineEnd = wd.isLtr() ? right : left;
    return s;
  }
  const bool reversed = wd.isInlineReversedPhysically();
  s.inlineStart = reversed ? bottom : top; s.inlineEnd = reversed ? top : bottom;
  s.blockStart = wd.isFlippedBlocks() ? right : left;
  s.blockEnd = wd.isFlippedBlocks() ? left : right;
  return s;
}

inline LogicalSize toLogicalSize(PhysicalSize s, WritingMode m) {
  return gfx::isHorizontal(m) ? LogicalSize{s.width, s.height} : LogicalSize{s.height, s.width};
}
inline PhysicalSize toPhysicalSize(LogicalSize s, WritingMode m) {
  return gfx::isHorizontal(m) ? PhysicalSize{s.inlineSize, s.blockSize} : PhysicalSize{s.blockSize, s.inlineSize};
}

// Offset relative to the BFC root's content box (LayoutNG's NGBfcOffset).
struct BfcOffset {
  LayoutUnit lineOffset, blockOffset;
  constexpr bool operator==(const BfcOffset&) const = default;
};

// Collapsing margins (CSS 2.1 §8.3.1): the largest positive and the most negative margin seen so far (LayoutNG's
// MarginStrut). Quirky margins (`__qem` UA margins, quirks mode) are kept apart: a quirky container ignores them at its
// start and leaves them out of what its end margins add to its size.
struct MarginStrut {
  LayoutUnit positiveMargin, negativeMargin, quirkyPositiveMargin;
  bool isQuirkyContainerStart = false;
  bool discardMargins = false;
  constexpr bool operator==(const MarginStrut&) const = default;
  void append(LayoutUnit margin, bool isQuirky) {
    if (isQuirkyContainerStart && isQuirky) return;
    if (margin < LayoutUnit()) negativeMargin = gfx::layoutMin(negativeMargin, margin);
    else if (isQuirky) quirkyPositiveMargin = gfx::layoutMax(quirkyPositiveMargin, margin);
    else positiveMargin = gfx::layoutMax(positiveMargin, margin);
  }
  LayoutUnit sum() const {
    if (discardMargins) return LayoutUnit();
    return gfx::layoutMax(positiveMargin, quirkyPositiveMargin) + negativeMargin;
  }
  // What the block-end margins add to the size of a quirky container (quirks mode <body> and <td>).
  LayoutUnit quirkyContainerSum() const { return discardMargins ? LayoutUnit() : positiveMargin + negativeMargin; }
  bool isEmpty() const {
    return discardMargins || (positiveMargin == LayoutUnit() && negativeMargin == LayoutUnit() &&
                              quirkyPositiveMargin == LayoutUnit());
  }
};

struct MinMaxSizes {
  LayoutUnit minSize, maxSize;
  constexpr bool operator==(const MinMaxSizes&) const = default;
  // CSS Sizing 3 §5.1 fit-content: min(max-content, max(min-content, available)).
  LayoutUnit shrinkToFit(LayoutUnit available) const {
    return gfx::layoutMax(minSize, gfx::layoutMin(maxSize, available));
  }
  MinMaxSizes& operator+=(LayoutUnit v) { minSize += v; maxSize += v; return *this; }
  void encompass(const MinMaxSizes& o) {
    minSize = gfx::layoutMax(minSize, o.minSize);
    maxSize = gfx::layoutMax(maxSize, o.maxSize);
  }
};
struct MinMaxSizesResult {
  MinMaxSizes sizes;
  bool dependsOnBlockConstraints = false;
  constexpr bool operator==(const MinMaxSizesResult&) const = default;
};
enum class MinMaxSizesType : uint8_t { Content, Intrinsic };

using gfx::kIndefiniteSize;

}  // namespace web::layout
