// CSS Scroll Snap 1: snap containers, snap areas, the choice of a snap position for an intended scroll, scroll-snap-stop,
// proximity and re-snapping after layout. The geometry is gathered from the layout tree into a SnapContainer (also
// published through layout::ScrollableArea::setSnapData); the choice is a pure function of it, which the unit tests
// drive directly.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "browser/scroll/scroll_util.h"
#include "dom/node.h"
#include "gfx/geometry.h"

namespace web::layout {
class ScrollableArea;
}  // namespace web::layout

namespace web::browser {

// One snap area (CSS Scroll Snap 1 §3.1) in the scroll origin space of its container, grown by its scroll-margin (§4).
struct SnapArea {
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  scroll::Edge alignX = scroll::Edge::None, alignY = scroll::Edge::None;  // scroll-snap-align, as physical edges
  bool stopAlways = false;                                                // scroll-snap-stop: always
  RefPtr<dom::Node> node;
  bool operator==(const SnapArea&) const = default;
};

struct SnapContainer {
  bool snapX = false, snapY = false;  // axes the scroll-snap-type snaps
  bool mandatory = false;             // false: proximity
  double portWidth = 0, portHeight = 0;
  double padLeft = 0, padTop = 0, padRight = 0, padBottom = 0;  // scroll-padding resolved against the scrollport (§3.2)
  gfx::Point minOffset, maxOffset;
  std::vector<SnapArea> areas;
  bool active() const { return (snapX || snapY) && !areas.empty(); }
  bool operator==(const SnapContainer&) const = default;
};

// What a scroll is going to do, from which the snap position is chosen (cc::SnapSelectionStrategy).
struct SnapRequest {
  enum class Kind : uint8_t {
    EndPosition,      // §6.1: a scroll that ends at `end` (scrollTo, the end of a gesture): the closest snap position
    Direction,        // a keyboard scroll: the next snap position past `start` in the direction of `end - start`
    EndAndDirection,  // a wheel or touch scroll: the closest to `end` among the positions past `start` in its direction
    Target            // re-snap after layout: keep the areas in `target` where they are, else the closest to `start`
  } kind = Kind::EndPosition;
  gfx::Point start, end;
  bool snapX = true, snapY = true;       // the axes this scroll moves (the others keep `end`)
  RefPtr<dom::Node> targetX, targetY;    // Kind::Target
};

struct SnapResult {
  gfx::Point offset;  // `end` with the snapped axes replaced
  bool snappedX = false, snappedY = false;
  RefPtr<dom::Node> targetX, targetY;  // the areas snapped to, for re-snapping
};

// CSS Scroll Snap 1 §3, §4: collects the container data of `area` from the layout tree; an inactive container when the
// scroller has no scroll-snap-type or no snap areas.
SnapContainer buildSnapContainer(layout::ScrollableArea& area);
// Publishes `container` as the area's layout::SnapContainerData.
void publishSnapData(layout::ScrollableArea& area, const SnapContainer& container);
// §6.1 "Choosing Snap Positions", §6.2 proximity, covering areas (§6.3), scroll-snap-stop. nullopt: nothing to snap.
std::optional<SnapResult> findSnapPosition(const SnapContainer&, const SnapRequest&);

}  // namespace web::browser
