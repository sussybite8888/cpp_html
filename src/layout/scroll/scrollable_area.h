// Per-box scroll state of scroll containers and the viewport (docs/design/layout.md §12, CSS Overflow 3 §3,
// CSSOM View §6). Scroll offsets are applied by paint and geometry queries, never by layout. Headless scrollbars
// have zero thickness (ARCHITECTURE.md §15). Created by w0-layout; owned afterwards by layout-block-sizing (snap data
// by browser-scroll).
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "gfx/geometry.h"
#include "layout/geometry/physical.h"
#include "layout/layout_types.h"

namespace web::layout {

class LayoutBox;

// CSS Scroll Snap 1 values; style does not declare computed types for them yet (contract change requested: move to
// style::ScrollSnapAlign / style::ScrollSnapType and alias here).
struct ScrollSnapAlign {
  enum class Value : uint8_t { None, Start, End, Center };
  Value block = Value::None, inlineAxis = Value::None;
  bool operator==(const ScrollSnapAlign&) const = default;
};
struct ScrollSnapType {
  enum class Axis : uint8_t { None, X, Y, Block, Inline, Both };
  enum class Strictness : uint8_t { Proximity, Mandatory };
  Axis axis = Axis::None;
  Strictness strictness = Strictness::Proximity;
  bool operator==(const ScrollSnapType&) const = default;
};
struct SnapAreaData {
  PhysicalRect rect;
  ScrollSnapAlign align;
  bool mustSnap = false;
};
struct SnapContainerData {
  ScrollSnapType type;
  PhysicalRect snapport;
  std::vector<SnapAreaData> areas;
  PhysicalBoxStrut scrollPadding;
};

class ScrollableArea {
 public:
  explicit ScrollableArea(LayoutBox&);
  LayoutBox& box() const { return box_; }
  gfx::Point scrollOffset() const { return offset_; }
  void setScrollOffset(gfx::Point, ScrollType);  // clamps; marks the box for paint
  gfx::Point minimumScrollOffset() const;        // RTL / flipped blocks: negative
  gfx::Point maximumScrollOffset() const;
  // Scrollable overflow relative to the padding box origin (CSS Overflow 3 §2.2), including the padding box.
  PhysicalRect scrollableOverflowRect() const;
  PhysicalSize visibleSize() const;  // the scrollport (padding box minus scrollbars)
  bool hasHorizontalScrollbar() const { return false; }
  bool hasVerticalScrollbar() const { return false; }
  LayoutUnit scrollbarThickness() const { return LayoutUnit(); }
  const SnapContainerData* snapData() const { return snapData_.get(); }
  void setSnapData(std::unique_ptr<SnapContainerData> d) { snapData_ = std::move(d); }

 private:
  LayoutBox& box_;
  gfx::Point offset_;
  std::unique_ptr<SnapContainerData> snapData_;
};

}  // namespace web::layout
