#include "browser/scroll/scroll_anchor.h"

#include <cmath>

#include "browser/scroll/scroll_util.h"
#include "dom/document.h"
#include "layout/layout_object.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser {

AnchoringTriggers::AnchoringTriggers(const style::ComputedStyle& s)
    : position(s.position()),
      inset{s.top(), s.right(), s.bottom(), s.left()},
      margin{s.marginTop(), s.marginRight(), s.marginBottom(), s.marginLeft()},
      padding{s.paddingTop(), s.paddingRight(), s.paddingBottom(), s.paddingLeft()},
      size{s.width(), s.height(), s.minWidth(), s.minHeight(), s.maxWidth(), s.maxHeight()},
      transform(s.transform()) {}

bool AnchoringTriggers::operator==(const AnchoringTriggers& o) const {
  if (position != o.position || !(transform == o.transform)) return false;
  for (int i = 0; i < 4; ++i)
    if (!(inset[i] == o.inset[i]) || !(margin[i] == o.margin[i]) || !(padding[i] == o.padding[i])) return false;
  for (int i = 0; i < 6; ++i)
    if (!(size[i] == o.size[i])) return false;
  return true;
}

namespace {

enum class Examine : uint8_t { Skip, Continue, Constrain, Return };

// Whether the candidate scrolls with the scroller: a fixed box never does, and a positioned box whose containing block is
// outside the scroller does not either (§2.2 "excluded subtree" of out-of-flow boxes).
bool mayMoveWithScroller(const layout::LayoutObject& candidate, const layout::LayoutBox& scroller) {
  if (!candidate.isBox()) return true;
  const style::ComputedStyle& s = candidate.style();
  if (s.position() == style::EPosition::Fixed) return false;
  if (s.position() == style::EPosition::Absolute) {
    const layout::LayoutBox* cb = candidate.containingBlockForAbsolutePosition();
    if (!cb) return false;
    if (scroller.isView()) return true;
    for (const layout::LayoutObject* p = cb; p; p = p->parent())
      if (p == &scroller) return true;
    return false;
  }
  return true;
}

struct Finder {
  layout::ScrollableArea& area;
  const layout::LayoutBox& scroller;
  gfx::DoubleRect visible;
  const layout::LayoutObject* found = nullptr;
  unsigned budget = 5000;  // candidates examined; a page with more keeps what it has rather than stalling a frame

  // Blink's ScrollAnchor::Examine.
  Examine examine(const layout::LayoutObject& c) {
    if (&c == &scroller) return Examine::Continue;
    if (scroll::currentStyle(c).overflowAnchor() == style::EOverflowAnchor::None) return Examine::Skip;
    if (c.isInline()) return Examine::Continue;
    if (!c.node() || c.node()->layoutObject() != &c) return Examine::Continue;  // anonymous and pseudo boxes are not in the DOM
    if (!c.isText() && !c.isBox()) return Examine::Skip;
    if (!mayMoveWithScroller(c, scroller)) return Examine::Skip;
    std::optional<gfx::DoubleRect> r = scroll::boundsInPort(c, area);
    if (!r) return Examine::Skip;
    const bool occupiesSpace = r->width > 0 && r->height > 0;
    if (!occupiesSpace || !visible.intersects(*r)) return Examine::Skip;
    // A scroll container's contents move with its own scrolling, not with the scroller's: it is the anchor itself.
    const bool scrolls = c.isBox() && static_cast<const layout::LayoutBox&>(c).scrollableArea() && !c.isView();
    return visible.contains(*r) || scrolls ? Examine::Return : Examine::Constrain;
  }

  // Blink's ScrollAnchor::FindAnchorRecursive, without the recursion: depth first, in tree order; a fully visible candidate
  // ends the search, a partly visible one is the answer unless one of its descendants is better.
  void find(const layout::LayoutObject& root) {
    struct Level {
      const layout::LayoutObject* next;  // the next child to look at
      Examine result;
    };
    std::vector<Level> stack;
    // True when the search is over.
    auto enter = [&](const layout::LayoutObject& c) {
      if (budget == 0) return true;
      --budget;
      const Examine result = examine(c);
      if (result == Examine::Constrain || result == Examine::Return) found = &c;
      if (result == Examine::Return) return true;
      if (result != Examine::Skip) stack.push_back({c.firstChild(), result});
      return false;
    };
    if (enter(root)) return;
    while (!stack.empty()) {
      Level& level = stack.back();
      if (!level.next) {
        if (level.result == Examine::Constrain) return;  // nothing better below it: it stays the anchor
        stack.pop_back();
        continue;
      }
      const layout::LayoutObject* child = level.next;
      level.next = child->nextSibling();
      if (enter(*child)) return;
    }
  }
};

}  // namespace

void ScrollAnchor::clear() {
  node_ = nullptr;
  chain_.clear();
}

void ScrollAnchor::save(layout::ScrollableArea& area) {
  const layout::LayoutBox& scroller = area.box();
  const style::ComputedStyle* style = scroll::scrollerStyle(area);
  const gfx::Point at = area.scrollOffset();
  if (!style || (at.x == 0 && at.y == 0) || style->overflowAnchor() == style::EOverflowAnchor::None) {
    clear();
    return;
  }
  // Keep the anchor while it is still in view; otherwise choose again (§2.2 chooses when scrolling moved the viewport).
  const gfx::DoubleRect port = scroll::portInViewport(area);
  const gfx::DoubleRect visible{0, 0, port.width, port.height};
  const layout::LayoutObject* object = node_ && node_->isConnected() ? node_->layoutObject() : nullptr;
  if (object) {
    std::optional<gfx::DoubleRect> r = scroll::boundsInPort(*object, area);
    if (!r || !visible.intersects(*r)) object = nullptr;
  }
  if (!object) {
    clear();
    Finder finder{area, scroller, visible};
    finder.find(scroller);
    if (!finder.found) return;
    object = finder.found;
    node_ = object->node();
  }
  // The corner that stays put is the top-left one, or the top-right one where inline content starts on the right.
  const style::WritingDirectionMode mode = style->writingDirection();
  rightCorner_ = mode.isFlippedBlocks() || !mode.isLtr();
  std::optional<gfx::DoubleRect> r = scroll::boundsInPort(*object, area);
  if (!r) {
    clear();
    return;
  }
  saved_ = {static_cast<float>(rightCorner_ ? r->right() : r->x), static_cast<float>(r->y)};
  chain_.clear();
  for (const layout::LayoutObject* p = object; p && p != &scroller; p = p->parent()) {
    if (p->node() && p->node()->layoutObject() == p && p->isBox()) chain_.push_back({p->node(), AnchoringTriggers(scroll::currentStyle(*p))});
  }
}

gfx::Point ScrollAnchor::adjustmentFor(layout::ScrollableArea& area, bool* suppressed) {
  if (suppressed) *suppressed = false;
  if (!node_) return {};
  const layout::LayoutObject* object = node_->isConnected() ? node_->layoutObject() : nullptr;
  if (!object) {
    clear();
    return {};
  }
  // An element scroller that has gone `overflow-anchor: none` stops anchoring (the viewport has no such property of its own: the
  // root element is a candidate like any other).
  if (!scroll::isViewport(area) && scroll::currentStyle(area.box()).overflowAnchor() == style::EOverflowAnchor::None) {
    clear();
    return {};
  }
  // Chrome keeps an anchor that was chosen before `overflow-anchor: none` was set on it or the scroller; the property only
  // decides who may be chosen (tests/probes/browser-scrolling/anchoring.js, anchorNoneAfterScroll).
  for (const Link& link : chain_) {
    const layout::LayoutObject* o = link.node->isConnected() ? link.node->layoutObject() : nullptr;
    if (!o || !(AnchoringTriggers(scroll::currentStyle(*o)) == link.triggers)) {
      clear();
      if (suppressed) *suppressed = true;
      return {};
    }
  }
  std::optional<gfx::DoubleRect> r = scroll::boundsInPort(*object, area);
  if (!r) return {};
  const gfx::Point now{static_cast<float>(rightCorner_ ? r->right() : r->x), static_cast<float>(r->y)};
  gfx::Point delta{now.x - saved_.x, now.y - saved_.y};
  // An axis at its origin does not anchor: content inserted before the anchor there should be seen, not scrolled past.
  const gfx::Point at = area.scrollOffset();
  if (at.x == 0) delta.x = 0;
  if (at.y == 0) delta.y = 0;
  if (std::fabs(delta.x) < 0.5f) delta.x = 0;
  if (std::fabs(delta.y) < 0.5f) delta.y = 0;
  return delta;
}

}  // namespace web::browser
