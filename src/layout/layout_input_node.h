// Layout input nodes (docs/design/layout.md §7): thin handles over LayoutBox used by algorithms. BlockNode::layout
// dispatches to the formatting context of the box and caches results. Created by w0-layout; owned afterwards by
// layout-block-sizing.
#pragma once

#include "base/ref_counted.h"
#include "layout/geometry/logical.h"

namespace web::style {
class ComputedStyle;
}

namespace web::layout {

class BlockBreakToken;
class ConstraintSpace;
class LayoutBox;
class LayoutResult;

class LayoutInputNode {
 public:
  LayoutInputNode() = default;
  LayoutBox* box() const { return box_; }
  bool isInline() const { return box_ && isInline_; }
  bool isBlock() const { return box_ && !isInline_; }
  const style::ComputedStyle& style() const;
  explicit operator bool() const { return box_ != nullptr; }
  bool operator==(const LayoutInputNode& o) const { return box_ == o.box_ && isInline_ == o.isInline_; }

 protected:
  LayoutInputNode(LayoutBox* box, bool isInline) : box_(box), isInline_(isInline) {}
  LayoutBox* box_ = nullptr;
  bool isInline_ = false;
};

class BlockNode final : public LayoutInputNode {
 public:
  BlockNode() = default;
  explicit BlockNode(LayoutBox* box) : LayoutInputNode(box, false) {}
  // Returns the cached result when the box is clean and the space equals the cached one (per cache slot), reuses it
  // with a new BFC offset when only that moved and nothing depends on floats, otherwise runs the algorithm.
  RefPtr<const LayoutResult> layout(const class ConstraintSpace&, const BlockBreakToken* = nullptr) const;
  MinMaxSizesResult computeMinMaxSizes(WritingMode containerWritingMode, MinMaxSizesType,
                                       const class ConstraintSpace&) const;
  // Only out-of-flow descendants or overflow changed: re-run OutOfFlowLayoutPart and overflow on the cached result.
  RefPtr<const LayoutResult> simplifiedLayout(const LayoutResult& previous, const class ConstraintSpace&) const;
  bool isFloating() const;
  bool isOutOfFlowPositioned() const;
  bool isReplaced() const;
  bool hasAspectRatio() const;
  LayoutInputNode firstChild() const;   // the InlineNode when the children are inline, else the first child box
  LayoutInputNode nextSibling() const;  // next sibling box (BlockNode)
};

}  // namespace web::layout
