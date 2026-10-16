// LineBoxFragmentBuilder: collects one line's text fragments, inline boxes and atomic inlines in logical
// coordinates of the containing block and produces a PhysicalLineBoxFragment (docs/design/layout.md §6, §10).
// Created by w0-layout; owned afterwards by layout-inline-lines.
#pragma once

#include <vector>

#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/writing_mode_converter.h"

namespace web::layout {

class LineBoxFragmentBuilder {
 public:
  LineBoxFragmentBuilder(const LayoutObject* containingBlock, WritingDirectionMode wd)
      : containingBlock_(containingBlock), wd_(wd) {}
  // `offset` is relative to the line box's logical top-left; returns the child index inside the line box.
  uint32_t addChild(RefPtr<const PhysicalFragment> f, LogicalOffset offset) {
    children_.push_back({std::move(f), offset});
    return static_cast<uint32_t>(children_.size() - 1);
  }
  void setInlineSize(LayoutUnit v) { inlineSize_ = v; }
  void setMetrics(FontHeight m) { metrics_ = m; }
  void setIsFirstLine(bool v) { isFirstLine_ = v; }
  bool isEmpty() const { return children_.empty(); }
  RefPtr<const PhysicalLineBoxFragment> toLineBoxFragment() {
    PhysicalLineBoxFragment::Init init;
    init.containingBlock = containingBlock_;
    init.size = toPhysicalSize({inlineSize_, metrics_.lineHeight()}, wd_.mode);
    init.metrics = metrics_;
    init.baseDirection = wd_.direction;
    init.isFirstLine = isFirstLine_;
    WritingModeConverter conv(wd_, init.size);
    for (Child& c : children_) init.children.push_back({c.fragment, conv.toPhysical(c.offset, c.fragment->size())});
    children_.clear();
    return PhysicalLineBoxFragment::create(std::move(init));
  }

 private:
  struct Child {
    RefPtr<const PhysicalFragment> fragment;
    LogicalOffset offset;
  };
  const LayoutObject* containingBlock_;
  WritingDirectionMode wd_;
  std::vector<Child> children_;
  LayoutUnit inlineSize_;
  FontHeight metrics_;
  bool isFirstLine_ = false;
};

}  // namespace web::layout
