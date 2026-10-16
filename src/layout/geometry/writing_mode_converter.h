// Logical <-> physical conversion inside an outer box of known physical size (CSS Writing Modes 4 §6, LayoutNG's
// WritingModeConverter). Header-only. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include "layout/geometry/logical.h"

namespace web::layout {

class WritingModeConverter {
 public:
  WritingModeConverter(WritingDirectionMode wd, PhysicalSize outerSize) : wd_(wd), outer_(outerSize) {}

  PhysicalOffset toPhysical(LogicalOffset o, PhysicalSize inner) const {
    PhysicalOffset p;
    if (wd_.isHorizontal()) {
      p.left = wd_.isLtr() ? o.inlineOffset : outer_.width - o.inlineOffset - inner.width;
      p.top = o.blockOffset;
      return p;
    }
    p.left = wd_.isFlippedBlocks() ? outer_.width - o.blockOffset - inner.width : o.blockOffset;
    p.top = wd_.isInlineReversedPhysically() ? outer_.height - o.inlineOffset - inner.height : o.inlineOffset;
    return p;
  }
  // The conversion is an involution per axis, so the inverse uses the same formulas.
  LogicalOffset toLogical(PhysicalOffset p, PhysicalSize inner) const {
    LogicalOffset o;
    if (wd_.isHorizontal()) {
      o.inlineOffset = wd_.isLtr() ? p.left : outer_.width - p.left - inner.width;
      o.blockOffset = p.top;
      return o;
    }
    o.blockOffset = wd_.isFlippedBlocks() ? outer_.width - p.left - inner.width : p.left;
    o.inlineOffset = wd_.isInlineReversedPhysically() ? outer_.height - p.top - inner.height : p.top;
    return o;
  }
  PhysicalRect toPhysical(const LogicalRect& r) const {
    PhysicalSize s = toPhysicalSize(r.size, wd_.mode);
    return {toPhysical(r.offset, s), s};
  }
  LogicalRect toLogical(const PhysicalRect& r) const {
    return {toLogical(r.offset, r.size), toLogicalSize(r.size, wd_.mode)};
  }
  WritingDirectionMode writingDirection() const { return wd_; }
  PhysicalSize outerSize() const { return outer_; }

 private:
  WritingDirectionMode wd_;
  PhysicalSize outer_;
};

}  // namespace web::layout
