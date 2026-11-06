// One physical axis of an out-of-flow box: the inset-modified containing block, automatic margins, alignment and what
// comes out of them (CSS Position 3 §4.3-§4.5, CSS Align 3 §6). No layout objects here: the numbers come in, the numbers
// go out, so that every rule stays in one place, with Chrome's behaviour noted where the spec leaves room.
#pragma once

#include <optional>

#include "layout/geometry/physical.h"

namespace web::layout {

// A self-alignment value along one physical axis, its logical keywords resolved. Position 3 §4.4.
enum class AxisAlignment : uint8_t {
  Normal,        // stretch or start, as the size allows; no shift back into the containing block
  Start,         // the side at the low coordinate
  End,           // the side at the high coordinate
  Center,
  Stretch,
  AnchorCenter,  // centered on the default anchor (Anchor Positioning 1 §3.5.1)
};
enum class AxisOverflow : uint8_t { Default, Safe, Unsafe };
enum class StaticEdge : uint8_t { Start, Center, End };  // start = the low coordinate

struct OutOfFlowAxisInput {
  LayoutUnit containingStart, containingEnd;     // what the insets are from (position-area: the grid area)
  LayoutUnit outerStart, outerEnd;               // the limits of the default overflow alignment
  std::optional<LayoutUnit> insetStart, insetEnd;
  std::optional<LayoutUnit> marginStart, marginEnd;  // nullopt: auto
  AxisAlignment alignment = AxisAlignment::Normal;  // (a stretch at a static position comes in resolved to its start side)
  AxisOverflow overflow = AxisOverflow::Default;
  // Both insets auto without position-area: where the box would have been.
  LayoutUnit staticPosition;
  StaticEdge staticEdge = StaticEdge::Start;
  // With an explicit alignment and both insets auto: the static-position rectangle (Position 3 §4.3.1).
  LayoutUnit staticRectStart, staticRectEnd;
  bool hasPositionArea = false;
  std::optional<LayoutUnit> anchorCenter;  // a default anchor exists: its center
  bool startDominant = true;               // the low coordinate is the containing block's start side
  bool isSelfBlockAxis = false;            // negative free space shares between auto margins
};

struct OutOfFlowAxisRange {
  LayoutUnit start, end;           // the inset-modified containing block
  LayoutUnit alignStart, alignEnd; // what alignment happens in: the same, except at a static position
  LayoutUnit clampStart, clampEnd; // where the default overflow alignment keeps the margin box
  AxisAlignment alignment = AxisAlignment::Normal;
  bool hasAutoInset = false, clampsToOuter = false, safe = false;
  // CSS 2.1 §10.3.7: an auto size fills its inset-modified containing block (non-replaced boxes only).
  bool stretchesAutoSize = false;
  LayoutUnit size() const { return (end - start).clampNegativeToZero(); }
};

OutOfFlowAxisRange computeOutOfFlowAxisRange(const OutOfFlowAxisInput&);

struct OutOfFlowAxisPlacement {
  LayoutUnit borderBoxStart, marginStart, marginEnd;
};
OutOfFlowAxisPlacement placeOutOfFlowAxis(const OutOfFlowAxisInput&, const OutOfFlowAxisRange&, LayoutUnit borderBoxSize);
// CSS Anchor Positioning 1 §5: the margin box leaves the inset-modified containing block.
bool overflowsOutOfFlowAxis(const OutOfFlowAxisRange&, const OutOfFlowAxisPlacement&, LayoutUnit borderBoxSize);

}  // namespace web::layout
