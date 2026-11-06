// The stack of open inline boxes while a line is placed, and what happens when each closes (CSS 2.1 §10.8, CSS Inline 3
// §3): the box's metrics join its parent's, `vertical-align` moves its content, and the box's rectangle is computed
// around its children (Blink's InlineBoxState and InlineLayoutStateStack). The state stays between lines: a box that
// wraps goes on with the metrics it had. Owned by layout-inline-lines.
#pragma once

#include <optional>
#include <vector>

#include "layout/inline/lines/logical_line_items.h"

namespace web::layout {

// The offset a `position: relative` style gives a box, in line coordinates (Blink's ComputeRelativeOffsetForInline).
LogicalOffset relativeOffsetForInline(const style::ComputedStyle&, WritingDirectionMode, LogicalSize available);

struct InlineBoxState {
  struct PendingPosition {  // CSS 2.1 §10.8.1: values aligned against the box they are in once that is complete
    size_t fragmentStart = 0, fragmentEnd = 0;
    FontHeight metrics;
    VerticalAlign verticalAlign = VerticalAlign::Baseline;
  };
  size_t fragmentStart = 0;
  const InlineItem* item = nullptr;
  const style::ComputedStyle* style = nullptr;
  const fonts::Font* font = nullptr;
  FontHeight metrics = emptyFontHeight();      // the box and its aligned subtree
  FontHeight textMetrics = emptyFontHeight();  // the box's own strut: font metrics with leading
  std::optional<LayoutUnit> textTop;           // of text in the box, from the baseline
  LayoutUnit textHeight;
  bool includeUsedFonts = false;  // `line-height: normal`: every font used in the box counts (CSS Inline 3 §2)
  bool needsBoxFragment = false, hasStartEdge = false, hasEndEdge = false;
  bool startedOnThisLine = false, closedOnThisLine = false;
  LayoutUnit marginInlineStart, marginInlineEnd;
  BoxStrut borders, padding;
  std::vector<PendingPosition> pendingDescendants;

  bool hasMetrics() const { return !isEmptyFontHeight(metrics); }
  // The strut (CSS 2.1 §10.8.1) of the box, or of the line for the root inline box.
  void computeTextMetrics(const style::ComputedStyle&, FontBaseline);
  void ensureTextMetrics(const style::ComputedStyle& s, FontBaseline baseline) {
    if (isEmptyFontHeight(textMetrics)) computeTextMetrics(s, baseline);
  }
  void resetTextMetrics() {
    metrics = textMetrics = emptyFontHeight();
    textTop.reset();
  }
  // `line-height: normal` is enlarged by the fonts the text actually used (layout.md §10, Blink's AccumulateUsedFonts).
  void accumulateUsedFonts(const ShapeResultView&, FontBaseline);
  LayoutUnit currentTextTop(FontBaseline) const;
};

class InlineLayoutStateStack {
 public:
  // Back to the start of a formatting context.
  void reset() {
    stack_.clear();
    boxData_.clear();
  }
  bool empty() const { return stack_.empty(); }
  size_t depth() const { return stack_.size(); }
  InlineBoxState& lineBoxState() { return stack_.front(); }
  InlineBoxState& current() { return stack_.back(); }
  const std::vector<InlineBoxState>& boxes() const { return stack_; }

  // Starts a line: the root inline box takes the line's strut, boxes still open from the line before start over without
  // their start edges (CSS Break 3 §5.4), `box-decoration-break: clone` aside.
  InlineBoxState* onBeginPlaceItems(const style::ComputedStyle& lineStyle, FontBaseline, bool lineHeightQuirk,
                                    LogicalLineItems&);
  // Opens an inline box from its open tag (with its edges) or an atomic inline (no box fragment).
  InlineBoxState* onOpenTag(const InlineItem&, const InlineItemResult&, bool needsBoxFragment, FontBaseline,
                            WritingMode, LogicalLineItems&);
  InlineBoxState* onCloseTag(LogicalLineItems&, InlineBoxState*, FontBaseline, WritingMode);
  // Ends the line: boxes that stay open end here without their end edges.
  void onEndPlaceItems(LogicalLineItems&, FontBaseline, WritingMode);

  // CSS 2.1 §9.2.1.1 and Unicode bidi: bidi reordering can split a box in several, each around a contiguous range.
  void prepareForReorder(LogicalLineItems&);
  void updateAfterReorder(LogicalLineItems&);
  // Walks the visual list from `position`, returns the end position, and places the boxes around their children.
  LayoutUnit computeInlinePositions(LogicalLineItems&, LayoutUnit position);
  // CSS 2.1 §9.4.3 relative positioning of inline boxes and what is in them. `available` is the containing block's
  // size.
  void applyRelativePositioning(LogicalLineItems&, WritingDirectionMode, LogicalSize available);
  // Inserted a child at `index`: ranges after it move.
  void childInserted(size_t index);
  // Makes InlineBox items out of what is left in the box data. `budget`: how many boxes may still be made; a page with
  // more on one formatting context is hostile and gets fewer rectangles rather than running out of memory.
  void createBoxFragments(LogicalLineItems&, size_t& budget);

 private:
  struct BoxData {
    size_t fragmentStart = 0, fragmentEnd = 0;
    const InlineItem* item = nullptr;
    LogicalRect rect;  // block offset and size from the placeholder, the rest from the children
    bool hasLineLeftEdge = false, hasLineRightEdge = false;
    LayoutUnit marginLineLeft, marginLineRight, marginBorderPaddingLineLeft, marginBorderPaddingLineRight;
    InlineBoxInfo info;
    unsigned parentBoxDataIndex = 0, fragmentedBoxDataIndex = 0;
  };
  enum class PositionPending : uint8_t { No, Yes };

  void addBoxFragmentPlaceholder(InlineBoxState&, LogicalLineItems&, FontBaseline, WritingMode);
  void addBoxData(InlineBoxState&, LogicalLineItems&, WritingMode);
  void endBoxState(InlineBoxState&, LogicalLineItems&, FontBaseline, WritingMode);
  PositionPending applyBaselineShift(InlineBoxState&, LogicalLineItems&, FontBaseline);
  FontHeight metricsForTopAndBottomAlign(const InlineBoxState&, const LogicalLineItems&) const;
  size_t updateBoxDataFragmentRange(LogicalLineItems&, size_t index, std::vector<BoxData>& fragmentedBoxes);
  void updateFragmentedBoxDataEdges(std::vector<BoxData>& fragmentedBoxes);

  std::vector<InlineBoxState> stack_;
  std::vector<BoxData> boxData_;
};

}  // namespace web::layout
