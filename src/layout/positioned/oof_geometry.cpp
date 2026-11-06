// See oof_geometry.h. CSS Position 3 §4, as Chrome 156 behaves where the spec leaves room (measured: positioned_test.cpp,
// tests/probes/layout-positioned/{insets,static,alignment,position-area}.html).
#include "layout/positioned/oof_geometry.h"

namespace web::layout {

OutOfFlowAxisRange computeOutOfFlowAxisRange(const OutOfFlowAxisInput& in) {
  OutOfFlowAxisRange r;
  r.safe = in.overflow == AxisOverflow::Safe;
  r.alignment = in.alignment;
  const bool anchorCentered = in.alignment == AxisAlignment::AnchorCenter && in.anchorCenter;
  if (!in.insetStart && !in.insetEnd && !in.hasPositionArea && !anchorCentered) {
    // Position 3 §4.3: both insets auto. An auto size fits what there is from the static position to the far side of the
    // containing block, and the box goes against the static position unless it says otherwise.
    r.hasAutoInset = true;
    AxisAlignment against;
    if (in.alignment == AxisAlignment::Normal) {
      r.alignStart = r.alignEnd = in.staticPosition;
      against = in.staticEdge == StaticEdge::Start ? AxisAlignment::Start
                : in.staticEdge == StaticEdge::End ? AxisAlignment::End : AxisAlignment::Center;
    } else {
      // §4.3.1 the static-position rectangle, as measured: an explicit alignment goes by that, and it never shifts back into
      // the containing block.
      r.alignStart = in.staticRectStart;
      r.alignEnd = in.staticRectEnd;
      against = in.alignment == AxisAlignment::AnchorCenter ? AxisAlignment::Center : in.alignment;
    }
    r.alignment = against;
    switch (against) {
      case AxisAlignment::End:
        r.start = in.containingStart;
        r.end = r.alignEnd;
        break;
      case AxisAlignment::Center: {
        const LayoutUnit center = r.alignStart + (r.alignEnd - r.alignStart) / 2;
        const LayoutUnit half = gfx::layoutMax(gfx::layoutMin(center - in.containingStart, in.containingEnd - center), LayoutUnit());
        r.start = center - half;
        r.end = center + half;
        break;
      }
      default:
        r.start = r.alignStart;
        r.end = in.containingEnd;
        break;
    }
    return r;
  }
  // Position 3 §4.4: an auto inset is zero. An inverted range gives way at an auto inset, or else at the end the containing
  // block does not start from (as measured).
  r.start = in.containingStart + in.insetStart.value_or(LayoutUnit());
  r.end = in.containingEnd - in.insetEnd.value_or(LayoutUnit());
  if (r.end < r.start) {
    if (in.insetStart && (!in.insetEnd || in.startDominant)) r.end = r.start;
    else r.start = r.end;
  }
  r.hasAutoInset = !in.insetStart || !in.insetEnd;
  r.alignStart = r.start;
  r.alignEnd = r.end;
  r.clampStart = gfx::layoutMin(in.outerStart, r.start);
  r.clampEnd = gfx::layoutMax(in.outerEnd, r.end);
  if (anchorCentered) {
    // Anchor Positioning 1 §3.5.1: the room on the narrower side of the anchor's center, on both sides of it.
    // The shift back is then into the range of the insets (as measured).
    const LayoutUnit half = gfx::layoutMax(gfx::layoutMin(*in.anchorCenter - r.start, r.end - *in.anchorCenter), LayoutUnit());
    r.clampStart = r.start;
    r.clampEnd = r.end;
    r.alignStart = *in.anchorCenter - half;
    r.alignEnd = *in.anchorCenter + half;
    r.alignment = AxisAlignment::Center;
    r.clampsToOuter = in.overflow != AxisOverflow::Unsafe;
    r.safe = false;
    return r;
  }
  if (r.alignment == AxisAlignment::AnchorCenter) r.alignment = AxisAlignment::Center;
  if (r.hasAutoInset) {
    // As measured: with one auto inset the box stays against the other one, whatever its alignment says.
    r.alignment = in.insetStart ? AxisAlignment::Start : in.insetEnd ? AxisAlignment::End : r.alignment;
    r.clampsToOuter = in.hasPositionArea && !in.insetStart && !in.insetEnd && in.overflow == AxisOverflow::Default;
    // position-area counts as insets of zero for this, though auto margins stay out of it.
    r.stretchesAutoSize = in.hasPositionArea && r.alignment == AxisAlignment::Stretch;
    return r;
  }
  // Position 3 §4.5: without safe or unsafe, an alignment stays in the containing block as far as it can. `normal`, which is
  // CSS 2.1's over-constrained start, does not (as measured).
  r.clampsToOuter = in.overflow == AxisOverflow::Default && (in.alignment != AxisAlignment::Normal || in.hasPositionArea);
  r.stretchesAutoSize = r.alignment == AxisAlignment::Normal || r.alignment == AxisAlignment::Stretch;
  return r;
}

OutOfFlowAxisPlacement placeOutOfFlowAxis(const OutOfFlowAxisInput& in, const OutOfFlowAxisRange& r, LayoutUnit size) {
  OutOfFlowAxisPlacement p;
  // CSS 2.1 §10.3.7 / §10.6.4: auto margins share what is left between two insets; with an auto inset they are zero. Below
  // zero they do so only in the box's block axis, and otherwise the containing block's start side keeps its place.
  LayoutUnit marginStart = in.marginStart.value_or(LayoutUnit()), marginEnd = in.marginEnd.value_or(LayoutUnit());
  if (!r.hasAutoInset && (!in.marginStart || !in.marginEnd)) {
    const LayoutUnit space = r.end - r.start - size;
    if (!in.marginStart && !in.marginEnd) {
      if (space > LayoutUnit() || in.isSelfBlockAxis) {
        marginStart = space / 2;
        marginEnd = space - marginStart;
      } else if (in.startDominant) {
        marginStart = LayoutUnit();
        marginEnd = space;
      } else {
        marginStart = space;
        marginEnd = LayoutUnit();
      }
    } else if (!in.marginStart) {
      marginStart = space - marginEnd;
    } else {
      marginEnd = space - marginStart;
    }
  }
  p.marginStart = marginStart;
  p.marginEnd = marginEnd;
  const LayoutUnit marginBox = size + marginStart + marginEnd;
  const LayoutUnit freeSpace = r.alignEnd - r.alignStart - marginBox;
  LayoutUnit offset;
  switch (r.alignment) {
    case AxisAlignment::End: offset = freeSpace; break;
    case AxisAlignment::Center: offset = freeSpace / 2; break;
    case AxisAlignment::Normal:
      // The start of the containing block, whichever coordinate that is (CSS 2.1 §10.3.7: the over-constrained case).
      offset = in.startDominant ? LayoutUnit() : freeSpace;
      break;
    default: break;
  }
  if (r.safe && freeSpace < LayoutUnit()) offset = LayoutUnit();
  LayoutUnit marginBoxStart = r.alignStart + offset;
  if (r.clampsToOuter) marginBoxStart = gfx::layoutMax(gfx::layoutMin(marginBoxStart, r.clampEnd - marginBox), r.clampStart);
  p.borderBoxStart = marginBoxStart + marginStart;
  return p;
}

bool overflowsOutOfFlowAxis(const OutOfFlowAxisRange& r, const OutOfFlowAxisPlacement& p, LayoutUnit size) {
  return p.borderBoxStart - p.marginStart < r.start || p.borderBoxStart + size + p.marginEnd > r.end;
}

}  // namespace web::layout
