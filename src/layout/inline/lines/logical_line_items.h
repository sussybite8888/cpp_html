// The flat list of one line's children while it is being built (Blink's LogicalLineItems). Coordinates are logical in
// the line: inline offsets grow from line-left whatever the direction, because bidi reordering has made the list
// visual, and block offsets grow towards line-under from the baseline at 0, until the line's ascent moves them to the
// line top. Owned by layout-inline-lines.
#pragma once

#include <memory>
#include <vector>

#include "layout/inline/line_info.h"
#include "layout/inline/lines/line_metrics.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"

namespace web::layout {

// What the box fragment of an inline box is made from. Sides are line-relative: bidi reordering can split a box, and
// the pieces share its edges by where they are on the line.
struct InlineBoxInfo {
  const InlineItem* item = nullptr;  // the open tag
  LayoutUnit borderLineLeft, borderLineRight, borderLineOver, borderLineUnder;
  LayoutUnit paddingLineLeft, paddingLineRight, paddingLineOver, paddingLineUnder;
  bool isFirstForNode = true, isLastForNode = true;
};

struct LogicalLineItem {
  enum class Kind : uint8_t {
    Placeholder,  // where the box fragment of an inline box goes; opaque to bidi reordering
    Text,         // a text fragment
    Spacer,       // takes room without a fragment: a hyphen (the painter draws it), combined text of only spaces
    Box,          // an atomic inline
    InlineBox,    // an inline box that is finished: empty, or made by createBoxFragments()
    OutOfFlow,    // a position in the line that takes no room
    Float,        // the same; floats are placed by the block flow
    BidiControl,  // only has a level: it can separate runs when reordering
  };
  static constexpr uint8_t kOpaqueBidiLevel = 0xFF;

  Kind kind = Kind::Placeholder;
  const InlineItem* item = nullptr;
  const InlineItemResult* result = nullptr;
  ShapeResultView shape;                    // Text
  uint32_t startOffset = 0, endOffset = 0;  // Text: the text-content range
  RefPtr<const LayoutResult> layoutResult;  // Box
  LogicalRect rect;                         // of the fragment; the inline offset holds the line-left margin at first
  LayoutUnit inlineSize;                    // the room it takes on the line, with margins for an atomic inline
  LayoutUnit marginLineLeft;                // set by computeInlinePositions
  uint8_t bidiLevel = kOpaqueBidiLevel;
  TextDirection containerDirection = TextDirection::Ltr;  // OutOfFlow: what its static position is relative to
  unsigned boxDataIndex = 0;   // 1 + the index in the box data of the box directly around it, for bidi reordering
  bool hiddenForPaint = false;   // Text: truncated, a shorter copy follows; Box: gone
  bool isTruncatedCopy = false;  // Text: the visible rest of a truncated text, not part of the text's own fragments
  bool isEllipsis = false;       // Text: the generated ellipsis (CSS Overflow 3 §3)
  bool isHyphenated = false;     // Text: the painter adds the hyphen after it
  std::shared_ptr<const InlineBoxInfo> box;  // InlineBox

  bool hasFragment() const {
    return kind == Kind::Text || kind == Kind::Spacer || kind == Kind::Box || kind == Kind::InlineBox;
  }
  bool hasInFlowFragment() const { return hasFragment(); }
  bool isPlaceholder() const { return kind == Kind::Placeholder; }
  bool isInlineBox() const { return kind == Kind::InlineBox; }
  bool isOpaqueToBidiReordering() const { return kind == Kind::Placeholder || kind == Kind::InlineBox; }
};

class LogicalLineItems {
 public:
  using Items = std::vector<LogicalLineItem>;
  void clear() { items_.clear(); }
  size_t size() const { return items_.size(); }
  bool empty() const { return items_.empty(); }
  LogicalLineItem& operator[](size_t i) { return items_[i]; }
  const LogicalLineItem& operator[](size_t i) const { return items_[i]; }
  Items::iterator begin() { return items_.begin(); }
  Items::iterator end() { return items_.end(); }
  Items::const_iterator begin() const { return items_.begin(); }
  Items::const_iterator end() const { return items_.end(); }
  LogicalLineItem& add(LogicalLineItem item) {
    items_.push_back(std::move(item));
    return items_.back();
  }
  void insert(size_t index, LogicalLineItem item) { items_.insert(items_.begin() + static_cast<long>(index), std::move(
      item)); }
  void swap(Items& other) { items_.swap(other); }
  void moveInBlockDirection(LayoutUnit delta) { moveInBlockDirection(delta, 0, items_.size()); }
  void moveInBlockDirection(LayoutUnit delta, size_t start, size_t end) {
    for (size_t i = start; i < end; ++i) items_[i].rect.offset.blockOffset += delta;
  }
  void moveInInlineDirection(LayoutUnit delta, size_t start, size_t end) {
    for (size_t i = start; i < end; ++i) items_[i].rect.offset.inlineOffset += delta;
  }
  // The first and the last child that takes part in the flow; null when there is none.
  LogicalLineItem* firstInFlowChild() {
    for (LogicalLineItem& item : items_)
      if (item.hasInFlowFragment() && !item.isInlineBox()) return &item;
    return nullptr;
  }
  LogicalLineItem* lastInFlowChild() {
    for (size_t i = items_.size(); i; --i)
      if (items_[i - 1].hasInFlowFragment() && !items_[i - 1].isInlineBox()) return &items_[i - 1];
    return nullptr;
  }

 private:
  Items items_;
};

}  // namespace web::layout
