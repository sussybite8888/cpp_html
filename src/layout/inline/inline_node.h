// InlineNode: the inline formatting context of a block container (docs/design/layout.md §10). Builds InlineItemsData
// (text content after white-space processing, items, offset mapping, bidi levels, shape results), kept on the box from
// one layout to the next while nothing in it changed. Created by w0-layout; owned afterwards by layout-inline-breaking.
#pragma once

#include "layout/inline/inline_item.h"
#include "layout/layout_input_node.h"

namespace web::layout {

class InlineNode final : public LayoutInputNode {
 public:
  InlineNode() = default;
  // The children of `block` in [first, end) form the formatting context (all children when first is null). A
  // range lets wave-0 block flow lay out runs of inline children between blocks without anonymous wrappers.
  explicit InlineNode(LayoutBox* block, class LayoutObject* first = nullptr, class LayoutObject* end = nullptr)
      : LayoutInputNode(block, true), first_(first), end_(end) {}
  // Builds lazily; ::first-line variant; a rebuild creates a new object (text fragments keep the old one alive).
  // The two variants have the same items and offsets: the first-line one has first-line styles and shape results.
  // Only the first call on a node checks that what it was built from is still there, because that walks every object:
  // a layout keeps one node for its lines (a copy made after that call is as good), not one per line.
  const RefPtr<const InlineItemsData>& itemsData(bool firstLine = false);
  // Collect items, process white space (CSS Text 3 §4.1.1), resolve bidi levels, shape; or find them on the box when
  // nothing changed. Call it again on a node that outlives a change to the tree.
  void prepareLayoutIfNeeded();
  // CSS Sizing 3 §4: the widest line with a break at every opportunity, and with breaks only where forced.
  MinMaxSizesResult computeMinMaxSizes(WritingMode, const class ConstraintSpace&, MinMaxSizesType);
  class LayoutObject* firstObject() const;
  class LayoutObject* endObject() const { return end_; }

 private:
  class LayoutObject* first_ = nullptr;
  class LayoutObject* end_ = nullptr;
  RefPtr<const InlineItemsData> data_, firstLineData_;
};

}  // namespace web::layout
