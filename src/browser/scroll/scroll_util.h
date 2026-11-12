// Helpers shared by the files of browser-scrolling (ScrollManager, snap, anchoring, input). Not a public header.
// A "scroller" is identified by its DOM node: the Document stands for the viewport (CSSOM View §6: the scrolling box of
// the viewport), an Element for its own scroll container. Layout objects are looked up from the node every time, so a
// scroller whose box went away between two frames is noticed instead of dereferenced.
#pragma once

#include <optional>

#include "gfx/geometry.h"
#include "style/computed_style.h"

namespace web::dom {
class Document;
class Node;
}  // namespace web::dom
namespace web::layout {
class LayoutBox;
class LayoutObject;
class ScrollableArea;
}  // namespace web::layout

namespace web::browser {

class Frame;

namespace scroll {

// The document's frame (null for a document without a browsing context).
Frame* frameOfDocument(dom::Document&);
Frame* frameOf(dom::Node&);

// The node that identifies `area` (the Document for the viewport scroller, else the element) and back. Null when the
// box is anonymous or the node has no box (any more).
dom::Node* nodeOf(const layout::ScrollableArea&);
layout::ScrollableArea* areaOf(dom::Node&);

bool isViewport(const layout::ScrollableArea&);
dom::Document* documentOf(const layout::ScrollableArea&);

// The element's current computed style. A change of a property that needs no layout (scroll-margin, overscroll-behavior,
// scroll-behavior, overflow-anchor, scroll-snap-stop) leaves the layout object holding the style it was built with, so these
// properties are read from here.
const style::ComputedStyle& currentStyle(const layout::LayoutObject&);

// The computed style that scroll-behavior, scroll-snap-type, scroll-padding and overscroll-behavior of `area` come from:
// its own, or the root element's for the viewport (CSS Scroll Snap 1 §2.1: the root's properties apply to the viewport).
const style::ComputedStyle* scrollerStyle(const layout::ScrollableArea&);
// The element whose `overflow` the viewport uses (CSS Overflow 3 §3.3): the root, or <body> when the root's is visible.
const style::ComputedStyle* viewportOverflowStyle(dom::Document&);

// The scroll container's padding box without scrollbars, in the frame's viewport (client) coordinates at the current
// scroll offsets; the viewport itself for the viewport scroller. Empty when the box has no geometry.
gfx::DoubleRect portInViewport(const layout::ScrollableArea&);

// The border box of `object` (the union of all its pieces) in the scroll origin space of `area`: the coordinates the
// area's scroll offsets index, which do not change when `area` scrolls (CSSOM View §6: the scroll origin is the padding
// box's top-left for an unflipped box).
std::optional<gfx::DoubleRect> boundsInContent(const layout::LayoutObject& object, const layout::ScrollableArea& area);
// The same, relative to the scrollport (client coordinates inside the scroller: they do change when it scrolls).
std::optional<gfx::DoubleRect> boundsInPort(const layout::LayoutObject& object, const layout::ScrollableArea& area);

// The nearest scroll container (or the view) that `object` scrolls with: the first box on its containing-block chain that
// has a scrollable area.
layout::LayoutBox* scrollContainerOf(const layout::LayoutObject& object);

// Whether the user can scroll `area` along an axis: the axis' overflow is auto or scroll (hidden and clip forbid user
// scrolls, CSS Overflow 3 §3.1) and there is room to move.
bool userScrollable(const layout::ScrollableArea&, bool horizontal);
bool canScroll(const layout::ScrollableArea&, bool horizontal, int direction);  // room to move toward `direction` (+1/-1)

// Layout is up to date: neither style nor layout work is pending, so geometry is the result of the last layout.
bool layoutIsClean(Frame&);

// Rounds like ScrollableArea::setScrollOffset (whole pixels, clamped to the scrollable range).
gfx::Point clampOffset(const layout::ScrollableArea&, gfx::Point);

// Physical alignment of a logical edge for a scroller with the given writing mode.
enum class Edge : uint8_t { None, Min, Max, Center };  // Min: left/top edge, Max: right/bottom edge

}  // namespace scroll
}  // namespace web::browser
