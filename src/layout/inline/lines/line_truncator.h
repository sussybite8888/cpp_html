// CSS Overflow 3 §3 text-overflow: ellipsis and §4 line-clamp: replaces what does not fit at the end of a line by an
// ellipsis (Blink's LineTruncator). Owned by layout-inline-lines.
#pragma once

#include "layout/inline/lines/inline_box_state.h"

namespace web::layout {

class LineTruncator {
 public:
  explicit LineTruncator(const LineInfo&);
  // `lineWidth`: where the line ends now. Items are positioned and in visual order. Returns where it ends after.
  LayoutUnit truncateLine(LayoutUnit lineWidth, LogicalLineItems&, InlineLayoutStateStack&);

 private:
  void setupEllipsis();
  bool ellipsizeChild(LayoutUnit lineWidth, bool isFirstChild, LogicalLineItem& child, LogicalLineItems&,
                      std::optional<LogicalLineItem>& truncated);
  bool truncateChild(LayoutUnit space, bool isFirstChild, const LogicalLineItem& child,
                     std::optional<LogicalLineItem>& truncated);
  void hideChild(LogicalLineItem& child, LogicalLineItems&);
  LogicalLineItem truncatedCopy(const LogicalLineItem& child, uint32_t keepGlyphs) const;
  LayoutUnit placeEllipsisNextTo(LogicalLineItems&, size_t index);

  const style::ComputedStyle* lineStyle_;
  LayoutUnit availableWidth_;
  TextDirection lineDirection_;
  ShapeResultView ellipsisShape_;
  LayoutUnit ellipsisWidth_;
  FontHeight ellipsisMetrics_;
};

}  // namespace web::layout
