// Physical layout geometry (docs/design/layout.md §4): offsets relative to the parent fragment's border-box top-left,
// sizes as width/height, in LayoutUnit. Header-only. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include "gfx/geometry.h"
#include "gfx/layout_unit.h"

namespace web::layout {

using gfx::LayoutUnit;

struct PhysicalSize {
  LayoutUnit width, height;
  constexpr bool operator==(const PhysicalSize&) const = default;
  bool isEmpty() const { return width <= LayoutUnit() || height <= LayoutUnit(); }
  gfx::LayoutSize toLayoutSize() const { return {width, height}; }
};

struct PhysicalOffset {
  LayoutUnit left, top;
  constexpr bool operator==(const PhysicalOffset&) const = default;
  PhysicalOffset operator+(const PhysicalOffset& o) const { return {left + o.left, top + o.top}; }
  PhysicalOffset operator-(const PhysicalOffset& o) const { return {left - o.left, top - o.top}; }
  PhysicalOffset operator-() const { return {-left, -top}; }
  PhysicalOffset& operator+=(const PhysicalOffset& o) { left += o.left; top += o.top; return *this; }
  PhysicalOffset& operator-=(const PhysicalOffset& o) { left -= o.left; top -= o.top; return *this; }
  gfx::LayoutPoint toLayoutPoint() const { return {left, top}; }
};

struct PhysicalRect {
  PhysicalOffset offset;
  PhysicalSize size;
  constexpr bool operator==(const PhysicalRect&) const = default;
  LayoutUnit x() const { return offset.left; }
  LayoutUnit y() const { return offset.top; }
  LayoutUnit width() const { return size.width; }
  LayoutUnit height() const { return size.height; }
  LayoutUnit right() const { return offset.left + size.width; }
  LayoutUnit bottom() const { return offset.top + size.height; }
  bool isEmpty() const { return size.isEmpty(); }
  PhysicalRect moved(PhysicalOffset d) const { return {offset + d, size}; }
  // Union treating empty rects as absent (CSS Overflow 3 §2.2 accumulation).
  void unite(const PhysicalRect& o) {
    if (o.isEmpty()) return;
    if (isEmpty()) { *this = o; return; }
    uniteEvenIfEmpty(o);
  }
  void uniteEvenIfEmpty(const PhysicalRect& o) {
    LayoutUnit l = gfx::layoutMin(x(), o.x()), t = gfx::layoutMin(y(), o.y());
    LayoutUnit r = gfx::layoutMax(right(), o.right()), b = gfx::layoutMax(bottom(), o.bottom());
    *this = {{l, t}, {r - l, b - t}};
  }
  gfx::LayoutRect toLayoutRect() const { return {offset.left, offset.top, size.width, size.height}; }
  gfx::DoubleRect toDoubleRect() const {
    return {offset.left.toDouble(), offset.top.toDouble(), size.width.toDouble(), size.height.toDouble()};
  }
};

struct BoxStrut;
struct WritingDirectionMode;

struct PhysicalBoxStrut {
  LayoutUnit top, right, bottom, left;
  constexpr bool operator==(const PhysicalBoxStrut&) const = default;
  LayoutUnit horizontalSum() const { return left + right; }
  LayoutUnit verticalSum() const { return top + bottom; }
  BoxStrut toLogical(WritingDirectionMode) const;  // defined in logical.h
};

}  // namespace web::layout
