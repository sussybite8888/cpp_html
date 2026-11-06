// What CSS Anchor Positioning 1 §5 tries for a box, and the style of one attempt: @position-try declarations through style
// (StyleEngine::styleForPositionTry), then try tactics as side permutations (TryTransform), which here also cover what the
// style side has no notion of (anchor() sides are in AnchorEvaluator, alignment and position-area in OutOfFlowLayoutPart).
#pragma once

#include <memory>
#include <vector>

#include "layout/positioned/out_of_flow_layout_part.h"
#include "style/computed_style.h"
#include "style/types/anchor.h"

namespace web::css {
class CSSPositionTryRule;
}

namespace web::layout {

struct TryOption {
  const css::CSSPositionTryRule* rule = nullptr;
  TryTransform transform;        // the insets, margins, sizes: in the writing mode of the box itself (§5.1)
  TryTransform anchorTransform;  // the sides anchor() names: in that of the containing block (as measured)
  style::PositionArea area;  // a <position-area> option: replaces the style's
};

// The base style first, then the box's position-try-fallbacks that exist. `baseOnly`: just the first.
std::vector<TryOption> positionTryOptions(const LayoutBox&, const std::shared_ptr<const style::ComputedStyle>& base,
                                          WritingDirectionMode containing, bool baseOnly);
std::shared_ptr<const style::ComputedStyle> positionTryStyle(const LayoutBox&, const std::shared_ptr<const style::ComputedStyle>& base,
                                                             const TryOption&);
// Whether an inset, margin or size of the style has anchor() or anchor-size() in it.
bool hasAnchorFunctions(const style::ComputedStyle&);
// §3.5: the scroll offset of the scrollers from the anchor up to the box's container. A fixed box in the viewport also goes by
// the viewport's.
PhysicalOffset accumulatedAnchorScroll(const AnchorScrollData&, bool fixedInViewport);
// §6 anchors-visible: a scroller on the way up from the anchor to `container` has it entirely out of view at its scroll offset of
// now.
bool isAnchorClippedAway(const LayoutBox& anchor, const LayoutBox& container);

}  // namespace web::layout
