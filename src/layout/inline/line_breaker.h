// LineBreaker: produces one LineInfo per line (docs/design/layout.md §10, Blink's LineBreaker): CSS Text 3 §5 soft wrap
// opportunities and overflow-wrap, §4.1.2 phase II of white-space processing (trailing spaces collapse or hang), inline
// box edges, atomic inlines, floats through the handler below, min- and max-content lines. It can run over many lines
// or be made anew per line from the previous line's break token (when each line has its own opportunity).
// Created by w0-layout; owned afterwards by layout-inline-breaking.
//
// Results (line_info.h), beyond the obvious:
//   * InlineItemResult::inlineSize of a hyphenated text excludes the hyphen, hyphenInlineSize is the hyphen's;
//     LineInfo::width counts both. Besides where a line breaks after U+00AD, a soft hyphen that ends the text shows.
//   * Combined upright text of only spaces is a Text result with no characters, isTextCombine and the inlineSize of
//     its box: it adds to the line like any other result, without a text fragment.
//   * A collapsible space at the line end is out of the result (Blink's phase II): endOffset stops before it and
//     trailingSpaceWidth says what it measured. Preserved trailing spaces are a result of their own with
//     hasOnlyTrailingSpaces, hasHangingTrailingSpace and the paragraph's bidiLevel, unless they reach the end of an
//     item that fits or has no opportunity before that (then they are in its result). LineInfo::hangWidth sums what is
//     at the end of the line either way; min-content leaves it out always, text-align as measured only when
//     !isLastLine.
//   * Atomic inlines come with layoutResult laid out in Content mode; inlineSize includes their margins, also given in
//     marginInlineStart/End. Blocks in inlines come alone on a line (isBlockInInline) and are left to the caller.
//   * Open and close tags come with borders, padding and margins per box-decoration-break; shape is only for text and
//     tabs. Float results have inlineSize 0: the handler below (or the caller, between lines) places them.
#pragma once

#include <optional>
#include <vector>

#include "layout/constraint_space.h"
#include "layout/exclusions/exclusion_space.h"
#include "layout/inline/inline_node.h"
#include "layout/inline/line_info.h"

namespace web::layout {

class LayoutBox;

// CSS 2.1 §9.5.1: a float met while a line is being filled goes on this line when it fits next to what is already there
// and no earlier float waits, moving the line's edges; otherwise below it. Placing floats belongs to the block flow
// (layout-block-sizing), so the line breaker asks. Without a handler every float waits for the end of the line.
class LineFloatHandler {
 public:
  virtual ~LineFloatHandler() = default;
  // The float's margin box inline size, for the fit test.
  virtual LayoutUnit floatInlineSize(LayoutBox&) = 0;
  // Called when the float fits (usedInlineSize + its size <= the line's opportunity, or it can be placed at all).
  // Places the float if rule 5 and clearance allow it and returns the new opportunity of the line; nullopt leaves it
  // for after the line. Rewinding never un-places it: the line just gets narrower.
  virtual std::optional<LineLayoutOpportunity> placeFloatOnLine(LayoutBox&, LayoutUnit usedInlineSize,
                                                                const LineLayoutOpportunity& current) = 0;
};

class BreakOpportunities;

class LineBreaker {
 public:
  enum class Mode : uint8_t { Content, MinContent, MaxContent };
  // The exclusion space is the block flow's business (LineFloatHandler below): the parameter is there for the contract.
  LineBreaker(InlineNode, Mode, const ConstraintSpace&, const LineLayoutOpportunity&, const InlineBreakToken*,
              ExclusionSpace*);
  ~LineBreaker();
  void nextLine(LineInfo* out);
  bool isFinished() const;

  // The opportunity of the next line (floats change it between lines).
  void setLineOpportunity(const LineLayoutOpportunity& o) { opportunity_ = o; }
  void setFloatHandler(LineFloatHandler* handler) { floatHandler_ = handler; }

 private:
  friend class TextWrapAlgorithms;
  enum class State : uint8_t { Continue, Trailing, Done, Overflow };
  enum class Whitespace : uint8_t { Leading, None, Unknown, Collapsible, Collapsed, Preserved };
  enum class BreakResult : uint8_t { Success, Overflow };
  struct TrailingCollapsibleSpace {
    size_t resultIndex = 0;
    bool hasShape = false;  // false: the space is all of the result
    ShapeResultView shape;  // the result without the space
    LayoutUnit inlineSize;
  };
  // Where a text can break.
  struct LineBreakResultData {
    uint32_t breakOffset = 0;
    bool isHyphenated = false, isOverflow = false;
    ShapeResultView shape;
  };

  void prepareNextLine(LineInfo&);
  void breakLine(LineInfo&);
  void finishLine(LineInfo&);
  void setCurrentStyle(const style::ComputedStyle&);
  LayoutUnit availableWidth() const;      // to fit: narrower with text-wrap: balance or pretty
  LayoutUnit lineAvailableWidth() const;  // to align in: what the block offers
  LayoutUnit availableWidthToFit() const { return availableWidth() + LayoutUnit::epsilon(); }
  LayoutUnit remainingAvailableWidth() const { return availableWidthToFit() - position_; }
  const InlineItem& currentItem() const { return data_->items[itemIndex_]; }
  StringView text() const { return data_->textContent.view(); }
  void moveToNextOf(const InlineItem&);
  void moveToNextOf(const InlineItemResult&);

  InlineItemResult& addItem(const InlineItem&, uint32_t endOffset, LineInfo&);
  InlineItemResult& addItem(const InlineItem& item, LineInfo& line) { return addItem(item, item.endOffset, line); }
  void handleText(const InlineItem&, LineInfo&);
  void handleEmptyText(const InlineItem&, LineInfo&);
  bool handleLeadingPreservedSpaces(const InlineItem&, LineInfo&);
  // `startsTheRun`: nothing of this text is on the line before these spaces.
  void handleTrailingSpaces(const InlineItem&, LineInfo&, bool startsTheRun = false);
  bool handleTextForFastMinContent(InlineItemResult&, const InlineItem&, LineInfo&);
  BreakResult breakText(InlineItemResult&, const InlineItem&, LayoutUnit available, LayoutUnit availableWithHyphens,
                        LineInfo&);
  bool shapeLine(const InlineItem&, uint32_t start, LayoutUnit available, unsigned options, LineBreakResultData&);
  ShapeResultView lineView(const InlineItem&, uint32_t start, uint32_t end, unsigned options) const;
  ShapeResultView shapeToEnd(const InlineItem&, uint32_t start, unsigned options) const;
  void handleControlItem(const InlineItem&, LineInfo&);
  void handleForcedBreak(const InlineItem&, LineInfo&);
  void handleBidiControlItem(const InlineItem&, LineInfo&);
  void handleAtomicInline(const InlineItem&, LineInfo&);
  void handleBlockInInline(const InlineItem&, LineInfo&);
  void handleFloat(const InlineItem&, LineInfo&);
  void handleOutOfFlowPositioned(const InlineItem&, LineInfo&);
  void handleOpenTag(const InlineItem&, LineInfo&);
  void handleCloseTag(const InlineItem&, LineInfo&);
  bool computeOpenTagResult(const InlineItem&, InlineItemResult&) const;
  void computeCanBreakAfter(InlineItemResult&) const;
  void computeCanBreakAfterNoWrap(InlineItemResult&) const;
  void handleOverflow(LineInfo&);
  void rewind(size_t newEnd, LineInfo&);
  void rewindOverflow(size_t newEnd, LineInfo&);
  void removeTrailingCollapsibleSpace(LineInfo&);
  void computeTrailingCollapsibleSpace(LineInfo&);
  void splitTrailingBidiPreservedSpace(LineInfo&);
  LayoutUnit addHyphen(LineInfo&, size_t resultIndex);
  LayoutUnit removeHyphen(LineInfo&);
  void shapeHyphen(InlineItemResult&, const InlineItem&) const;
  void recalcClonedBoxDecorations();
  bool canBreakAfterLast(const LineInfo&) const;
  bool isBreakable(uint32_t offset) const;
  void computeBaseDirection();

  // The break to take instead of the widest fit (text-wrap: balance, pretty).
  void applyTextWrap(LineInfo&);
  bool textWrapDisabled_ = false;

  InlineNode node_;
  Mode mode_;
  const ConstraintSpace& space_;
  LineLayoutOpportunity opportunity_;
  LineFloatHandler* floatHandler_ = nullptr;
  RefPtr<const InlineItemsData> data_;
  uint32_t itemIndex_ = 0, textOffset_ = 0;

  // The line in progress.
  State state_ = State::Continue;
  Whitespace trailingWhitespace_ = Whitespace::Leading;
  LayoutUnit position_;
  std::optional<LayoutUnit> overrideAvailableWidth_;
  const style::ComputedStyle* currentStyle_ = nullptr;
  bool autoWrap_ = true, breakAnywhereIfOverflow_ = false, overrideBreakAnywhere_ = false, softHyphenEnabled_ = true,
       breakSpaces_ = false;
  std::shared_ptr<const BreakOpportunities> breaks_;
  std::optional<TrailingCollapsibleSpace> trailingCollapsibleSpace_;
  std::optional<size_t> hyphenIndex_;
  bool isFirstFormattedLine_ = true, previousLineHadForcedBreak_ = false, isAfterForcedBreak_ = false;
  bool forceNonEmptyIfLastLine_ = false;
  bool hasPendingFloat_ = false;  // a float of this line waits: later floats may not go above it (CSS 2.1 §9.5.1)
  gfx::TextDirection baseDirection_ = gfx::TextDirection::Ltr;
  size_t paragraphEnd_ = 0;  // computeBaseDirection: `unicode-bidi: plaintext` looks once per paragraph
  LayoutUnit clonedBoxDecorationsInitialSize_;
  std::vector<uint32_t> openTags_;  // recalcClonedBoxDecorations: the boxes open before item openTagsUpTo_
  uint32_t openTagsUpTo_ = 0;
  std::optional<std::pair<uint32_t, size_t>> lastRewind_;  // (from item, to result index): rewind loop detector
};

}  // namespace web::layout
