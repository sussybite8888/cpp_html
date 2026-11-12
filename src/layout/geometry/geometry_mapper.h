// The one geometry-mapping API (docs/design/layout.md §16, ARCHITECTURE.md §9). CSSOM View, the layout JSON writer,
// paint's property-tree builder, hit testing, IntersectionObserver, ResizeObserver and scrollIntoView use only this
// API; no other code walks fragments to compute positions. Every query is O(depth): boxes are located through
// LayoutBox::offsetInContainerFragment/fragmentContainer, inline pieces through fragmentRefs().
// Real in wave 0 (w0-layout); owned afterwards by layout-block-sizing.
#pragma once

#include <optional>
#include <vector>

#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "layout/geometry/physical.h"

namespace web::dom {
class Element;
}

namespace web::layout {

class LayoutView;
class LayoutBox;
class LayoutObject;
class LayoutText;
class PhysicalFragment;
struct InlineFragmentRef;

// kIncludeChildFrameOffset goes on from a frame's viewport to the element that holds the frame, which only the browser
// layer knows (layout does not depend on it): it installs this at startup. Without it the walk ends at the viewport.
using FrameOwnerLookup = dom::Element* (*)(const LayoutView&);
void setFrameOwnerLookup(FrameOwnerLookup);

// Transform of a box's fragment in its own local space (origin at its border-box top-left; the caller adds the
// fragment offset): CSS Transforms 2 §6 `translate`, `rotate`, `scale`, offset-* (Motion Path 1 §4), `transform` about
// `transform-origin` in the `transform-box`, with the perspective of the box containing it (zoom is in the computed
// values). Identity when none apply.
gfx::Transform transformForBox(const LayoutBox&, size_t fragmentIndex = 0);
// The same for a border box of the given size, for a fragment the box does not have yet. The containing block is needed for
// offset-path; a container building its own fragment says what it is going to be, otherwise its fragment is used.
struct OffsetPathContainer {
  PhysicalSize size;
  PhysicalBoxStrut borders, padding;
};
gfx::Transform transformForBoxOfSize(const LayoutBox&, PhysicalSize, const OffsetPathContainer* = nullptr);

enum MapFlags : uint32_t { kIncludeScroll = 1, kIncludeSticky = 2, kIncludeAnchorScroll = 4, kApplyClips = 8,
  kStopAtFrameRoot = 16, kIncludeChildFrameOffset = 32, kUseBorderBox = 0, kUseContentBox = 64, kUsePaddingBox = 128 };

// Quads of the object (one per fragment / line piece) in viewport (client) coordinates of its frame. Applies
// ancestor transforms, scroll offsets, sticky offsets (StickyConstraints), anchor scroll adjustments
// (AnchorScrollData), fixed positioning and, with kApplyClips, overflow clips along the containing-block chain.
std::vector<gfx::DoubleQuad> mapLocalQuadsToViewport(const LayoutObject&, uint32_t flags = kIncludeScroll |
                                                     kIncludeSticky | kIncludeAnchorScroll);
// `local` is in the object's own space for boxes, in its containing box's space for inline-level objects.
gfx::DoubleQuad mapLocalRectToAncestor(const LayoutObject&, const PhysicalRect& local, const LayoutBox* ancestor,
                                       uint32_t flags);  // ancestor == null: viewport
PhysicalOffset fragmentOffsetInRoot(const LayoutBox&, size_t fragmentIndex);  // untransformed, for paint offsets
// CSS Position 3 §3.4: how far a sticky box is moved at its scroll container's current scroll offset (zero for any other box).
// The one query the mapper and paint's property trees share.
PhysicalOffset stickyOffsetOf(const LayoutBox&, size_t fragmentIndex = 0);
// Text pieces: one quad per PhysicalTextFragment overlapping [start, end) of the node's DOM offsets.
std::vector<gfx::DoubleQuad> textQuads(const LayoutText&, uint32_t domStart, uint32_t domEnd, uint32_t flags);

// The fragment an inline fragment ref designates and its rect in the containing box's coordinates (null when the
// ref is stale, e.g. the containing block has not been laid out since a change).
const PhysicalFragment* resolveInlineFragmentRef(const InlineFragmentRef&, PhysicalRect* rectInContainingBox);

}  // namespace web::layout
