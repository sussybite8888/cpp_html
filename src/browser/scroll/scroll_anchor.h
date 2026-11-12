// CSS Scroll Anchoring 1: the anchor node of a scroller, the position it had before layout, the adjustment that keeps it
// there afterwards, and the suppression triggers (§2.3) that cancel an adjustment. ScrollManager owns one ScrollAnchor per
// scroller that has been scrolled and drives it around layout (`save` while layout is clean, `adjustmentFor` after it).
#pragma once

#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "dom/node.h"
#include "gfx/geometry.h"
#include "style/computed_style.h"

namespace web::layout {
class LayoutObject;
class ScrollableArea;
}  // namespace web::layout

namespace web::browser {

// The computed values whose change on the anchor node or one of its ancestors up to the scroller suppresses the adjustment
// (CSS Scroll Anchoring 1 §2.3 "suppression triggers"): the box's position and size and its offset from the containing block.
struct AnchoringTriggers {
  style::EPosition position = style::EPosition::Static;
  style::Length inset[4], margin[4], padding[4], size[6];  // top right bottom left; width height min-w min-h max-w max-h
  style::TransformOperations transform;
  explicit AnchoringTriggers(const style::ComputedStyle&);
  bool operator==(const AnchoringTriggers&) const;
};

class ScrollAnchor {
 public:
  // §2.2 "Anchor node selection": the node, or null.
  dom::Node* node() const { return node_.get(); }
  void clear();
  // Chooses an anchor when there is none (the scroller has to be scrolled away from its origin, and `overflow-anchor` not
  // none) and records the anchor's position in the scrollport and the triggers' values. Layout has to be clean.
  void save(layout::ScrollableArea& area);
  // §2.4 "Adjusting the scroll position": how far the scroller has to scroll for the anchor to keep its place. Zero when no
  // anchor, no movement, or a suppression trigger fired (which also forgets the anchor, since it has to be chosen again).
  gfx::Point adjustmentFor(layout::ScrollableArea& area, bool* suppressed = nullptr);

 private:
  struct Link {
    RefPtr<dom::Node> node;
    AnchoringTriggers triggers;
  };
  RefPtr<dom::Node> node_;
  bool rightCorner_ = false;      // the anchor's top-right corner is tracked (RTL and vertical-rl scrollers)
  gfx::Point saved_;              // the tracked corner in the scrollport's coordinates
  std::vector<Link> chain_;       // anchor first, then its ancestors up to (excluding) the scroller
};

}  // namespace web::browser
