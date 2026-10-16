// InlineLayoutAlgorithm: places one line box per LineInfo into the container's builder and records fragmentRefs()
// on every LayoutText and LayoutInline it places (docs/design/layout.md §10). Created by w0-layout (naive line
// boxes); owned afterwards by layout-inline-lines.
#pragma once

#include "layout/constraint_space.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/inline/inline_node.h"

namespace web::layout {

class InlineLayoutAlgorithm {
 public:
  InlineLayoutAlgorithm(InlineNode, const ConstraintSpace&, const InlineBreakToken*, BoxFragmentBuilder& container);
  // Lays out the lines starting at `blockOffset` (logical, in the container) and returns the result of the last
  // line placed (null when no line box was created); blockEnd() is the block offset after the last line.
  RefPtr<const LayoutResult> layout();
  void setBlockOffset(LayoutUnit v) { blockOffset_ = v; }
  LayoutUnit blockEnd() const { return blockEnd_; }
  std::optional<LayoutUnit> firstBaseline() const { return firstBaseline_; }
  std::optional<LayoutUnit> lastBaseline() const { return lastBaseline_; }

 private:
  InlineNode node_;
  const ConstraintSpace& space_;
  const InlineBreakToken* breakToken_;
  BoxFragmentBuilder& container_;
  LayoutUnit blockOffset_, blockEnd_;
  std::optional<LayoutUnit> firstBaseline_, lastBaseline_;
};

}  // namespace web::layout
