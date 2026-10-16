// LineBreaker: produces one LineInfo per line (docs/design/layout.md §10). Created by w0-layout (forced breaks
// only); owned afterwards by layout-inline-items.
#pragma once

#include "layout/constraint_space.h"
#include "layout/exclusions/exclusion_space.h"
#include "layout/inline/inline_node.h"
#include "layout/inline/line_info.h"

namespace web::layout {

class LineBreaker {
 public:
  enum class Mode : uint8_t { Content, MinContent, MaxContent };
  LineBreaker(InlineNode, Mode, const ConstraintSpace&, const LineLayoutOpportunity&, const InlineBreakToken*,
              ExclusionSpace*);
  void nextLine(LineInfo* out);
  bool isFinished() const;

 private:
  InlineNode node_;
  Mode mode_;
  const ConstraintSpace& space_;
  LineLayoutOpportunity opportunity_;
  ExclusionSpace* exclusionSpace_;
  RefPtr<const InlineItemsData> data_;
  uint32_t itemIndex_ = 0, textOffset_ = 0;
  bool isFirstLine_ = true;
};

}  // namespace web::layout
