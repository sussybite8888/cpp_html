// LineInfo / InlineItemResult (docs/design/layout.md §10; field lists follow Blink's NGInlineItemResult and
// NGLineInfo). Declared by w0-layout; owned by layout-inline-lines.
#pragma once

#include <memory>
#include <vector>

#include "layout/fragment/break_token.h"
#include "layout/geometry/logical.h"
#include "layout/inline/inline_item.h"
#include "layout/inline/shape_result_view.h"
#include "style/computed_style.h"

namespace web::layout {

class LayoutResult;
struct RubyColumn;  // layout-ruby

struct InlineItemResult {
  const InlineItem* item = nullptr;
  uint32_t itemIndex = 0;
  uint32_t startOffset = 0, endOffset = 0;            // text-content offsets
  LayoutUnit inlineSize;
  LayoutUnit marginInlineStart, marginInlineEnd;      // inline boxes
  BoxStrut borders, padding;                          // open/close tags
  ShapeResultView shape;                              // text items
  std::shared_ptr<const fonts::ShapeResult> hyphenShape;  // when isHyphenated
  LayoutUnit hyphenInlineSize;
  RefPtr<const LayoutResult> layoutResult;            // atomic inlines, block-in-inline
  LayoutUnit trailingSpaceWidth;                      // hangable/collapsible trailing space (text-align, overflow)
  unsigned expansionOpportunityCount = 0;             // CSS Text 3 §7 justification
  uint8_t bidiLevel = 0;                              // per-result level for L2 reordering
  std::shared_ptr<const RubyColumn> rubyColumn;       // ruby base/annotation pairing (layout-ruby)
  bool canBreakAfter = false, hasOnlyTrailingSpaces = false, isHyphenated = false, shouldCreateLineBox = false,
       hasEdge = false, mayBreakInside = false, isTextCombine = false, isEllipsis = false,
       hasHangingTrailingSpace = false, isForcedBreak = false;
};

struct LineInfo {
  std::vector<InlineItemResult> results;
  LayoutUnit availableWidth, width, textIndent, hangWidth /* hanging punctuation + spaces */;
  LayoutUnit annotationBlockStartAdjustment, annotationBlockEndOverflow;  // ruby annotations
  bool isFirstLine = false, isLastLine = false, hasForcedBreak = false, isEmptyLine = false, hasOverflow = false,
       isBlockInInline = false, hasTrailingSpaces = false, needsAccurateEndPosition = false, hasEllipsis = false,
       hasTextCombine = false, isRubyBase = false, isRubyText = false;
  unsigned expansionOpportunityCount = 0;
  RefPtr<const InlineBreakToken> breakToken;
  TextDirection baseDirection = TextDirection::Ltr;
  style::ETextAlign textAlign{};
  const style::ComputedStyle* lineStyle = nullptr;  // ::first-line or the block's style
  uint32_t startOffset = 0, endOffset = 0;          // text-content range of the line
};

}  // namespace web::layout
