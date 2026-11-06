// Turns the results of one line into its flat list of items in visual order: open and close tags go through the box
// stack, text, atomic inlines and the rest become items (CSS 2.1 §10.8, UAX #9 L2; Blink's LogicalLineBuilder). Owned
// by layout-inline-lines.
#pragma once

#include <unordered_set>

#include "layout/inline/lines/inline_box_state.h"

namespace web::layout {

class LogicalLineBuilder {
 public:
  struct Params {
    InlineLayoutStateStack* states = nullptr;
    FontBaseline baseline = FontBaseline::Alphabetic;
    bool lineHeightQuirk = false;
    WritingMode mode = WritingMode::HorizontalTb;
    TextDirection containerDirection = TextDirection::Ltr;
    LayoutUnit percentBase;  // what percentages of margins resolve against, as the line breaker's
    const std::unordered_set<const LayoutObject*>* culledInlines = nullptr;
    bool isBidiEnabled = false;
  };
  explicit LogicalLineBuilder(const Params& params) : p_(params) {}

  void createLine(LineInfo&, LogicalLineItems&);
 private:
  InlineBoxState* handleOpenTag(const InlineItem&, const InlineItemResult&, LogicalLineItems&);
  InlineBoxState* handleCloseTag(const InlineItem&, LogicalLineItems&, InlineBoxState*);
  void placeText(const InlineItem&, const InlineItemResult&, LogicalLineItems&, InlineBoxState*);
  void placeControl(const InlineItem&, const InlineItemResult&, LogicalLineItems&, InlineBoxState*);
  void placeTextCombine(const InlineItem&, const InlineItemResult&, LogicalLineItems&, InlineBoxState*);
  InlineBoxState* placeAtomicInline(const InlineItem&, const InlineItemResult&, LogicalLineItems&);
  void placeLayoutResult(const InlineItem&, const InlineItemResult&, LogicalLineItems&, InlineBoxState*);
  void bidiReorder(TextDirection base, LogicalLineItems&);

  Params p_;
};

// CSS Display 3 §2.7: whether the box was inline-level before it was blockified. See the .cpp for what this can know.
bool isOriginallyInlineLevel(const LayoutObject&);

}  // namespace web::layout
