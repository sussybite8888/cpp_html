// Wheel and keyboard scrolling: the default actions of wheel and scrolling key events (UI Events §3.6 default actions; CSS
// Overflow 3 §3.1 user scrolling; CSS Overscroll Behavior 1 for scroll chaining). The EventHandler decides whether the event is
// delivered and cancelled; this decides what scrolls and how (instant for precise deltas, animated for lines, pages and keys,
// snapped by CSS Scroll Snap 1 §6.1).
#include <algorithm>
#include <cmath>
#include <functional>

#include "browser/frame.h"
#include "browser/input/event_handler.h"
#include "browser/page.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/scroll/scroll_state.h"
#include "browser/scroll/scroll_util.h"
#include "dom/document.h"
#include "dom/element.h"
#include "html/frame_owner.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/hit_test/hit_test.h"

namespace web::browser {

namespace {

constexpr double kPixelsPerLine = 40;        // Blink's kPixelsPerLineStep
constexpr double kMinFractionToStepWhenPaging = 0.875;
constexpr double kMaxOverlapBetweenPages = 40;  // a page step leaves at most this much of the old page in view (measured: 560 of 600)
constexpr double kToExtreme = 1e9;           // Home and End

// The scroll containers from the innermost one holding `start` outwards, ending with the frame's viewport.
std::vector<layout::ScrollableArea*> scrollChainOf(Frame& frame, dom::Node* start) {
  std::vector<layout::ScrollableArea*> chain;
  const layout::LayoutObject* object = nullptr;
  for (dom::Node* n = start; n && !object; n = n->parentNode())
    if (&n->document() == frame.document()) object = n->layoutObject();
  const layout::LayoutBox* box = nullptr;
  if (object) {
    box = object->isBox() && static_cast<const layout::LayoutBox*>(object)->scrollableArea() ? static_cast<const layout::LayoutBox*>(object)
                                                                                               : scroll::scrollContainerOf(*object);
  }
  for (; box; box = scroll::scrollContainerOf(*box))
    if (layout::ScrollableArea* area = box->scrollableArea()) chain.push_back(area);
  if (chain.empty() || !chain.back()->box().isView()) chain.push_back(&frame.layoutView().viewportScroller());
  return chain;
}

bool hasRange(const layout::ScrollableArea& area, bool horizontal) {
  const gfx::Point lo = area.minimumScrollOffset(), hi = area.maximumScrollOffset();
  return horizontal ? lo.x < hi.x : lo.y < hi.y;
}

}  // namespace

// What one scroller does with a user scroll: Moved (it took the delta), Blocked (it could not move but
// overscroll-behavior keeps the delta from reaching its ancestors), or NotMoved (try the next one).
enum class ScrollerOutcome : uint8_t { NotMoved, Moved, Blocked };

static ScrollerOutcome scrollOne(layout::ScrollableArea& area, ScrollerState& st, UserScrollKind kind, KeyScroll key, double dx,
                                 double dy,
                                 const std::function<void(layout::ScrollableArea&, ScrollerState&, gfx::Point, UserScrollKind, bool)>& apply) {  // apply(..., snaps)
  const gfx::Point current = area.scrollOffset();
  gfx::Point base = current;
  if (st.anim && st.animUser && kind != UserScrollKind::WheelPrecise) base = st.anim->target();  // held keys accumulate
  const layout::PhysicalSize visible = area.visibleSize();
  if (kind == UserScrollKind::Key) {
    const double h = visible.height.toDouble();
    const double pageY = std::max(1.0, std::round(std::max(h * kMinFractionToStepWhenPaging, h - kMaxOverlapBetweenPages)));
    switch (key) {
      case KeyScroll::LineUp: dx = 0; dy = -kPixelsPerLine; break;
      case KeyScroll::LineDown: dx = 0; dy = kPixelsPerLine; break;
      case KeyScroll::LineLeft: dy = 0; dx = -kPixelsPerLine; break;
      case KeyScroll::LineRight: dy = 0; dx = kPixelsPerLine; break;
      case KeyScroll::PageUp: dx = 0; dy = -pageY; break;
      case KeyScroll::PageDown: dx = 0; dy = pageY; break;
      case KeyScroll::Home: dx = 0; dy = -kToExtreme; break;
      case KeyScroll::End: dx = 0; dy = kToExtreme; break;
    }
  }
  const bool usableX = dx != 0 && scroll::userScrollable(area, true), usableY = dy != 0 && scroll::userScrollable(area, false);
  gfx::Point want = base;
  if (usableX) want.x = static_cast<float>(std::clamp(static_cast<double>(base.x) + dx, -kToExtreme, kToExtreme));
  if (usableY) want.y = static_cast<float>(std::clamp(static_cast<double>(base.y) + dy, -kToExtreme, kToExtreme));
  gfx::Point target = scroll::clampOffset(area, want);
  if (target == base) {
    // Could not move: CSS Overscroll Behavior 1 §3 keeps the scroll from chaining past a scroll container that could have scrolled
    // along the axis when its overscroll-behavior is not auto.
    const style::ComputedStyle* s = scroll::scrollerStyle(area);
    if (!s) return ScrollerOutcome::NotMoved;
    const bool blockX = usableX && hasRange(area, true) && s->overscrollBehaviorX() != style::EOverscrollBehavior::Auto;
    const bool blockY = usableY && hasRange(area, false) && s->overscrollBehaviorY() != style::EOverscrollBehavior::Auto;
    return blockX || blockY ? ScrollerOutcome::Blocked : ScrollerOutcome::NotMoved;
  }
  // Snapping: keys choose the next position in their direction, wheel input the closest one to where it would end among
  // those in its direction (CSS Scroll Snap 1 §6.1). A scroller that snaps animates even for precise deltas.
  bool snaps = false;
  {
    const style::ComputedStyle* s = scroll::scrollerStyle(area);
    if (s && s->scrollSnapType().axis != style::ScrollSnapType::Axis::None) {
      SnapContainer container = buildSnapContainer(area);
      snaps = container.active();
      SnapRequest request;
      request.kind = kind == UserScrollKind::Key ? SnapRequest::Kind::Direction : SnapRequest::Kind::EndAndDirection;
      request.start = base;
      request.end = target;
      request.snapX = target.x != base.x;
      request.snapY = target.y != base.y;
      if (std::optional<SnapResult> r = findSnapPosition(container, request)) {
        target = scroll::clampOffset(area, r->offset);
        if (request.snapX) st.snapTargetX = r->snappedX ? r->targetX : nullptr;
        if (request.snapY) st.snapTargetY = r->snappedY ? r->targetY : nullptr;
      } else if (container.active() && container.mandatory) {
        // Nothing to snap to in that direction: a mandatory container stays where it is.
        return ScrollerOutcome::Blocked;
      }
      if (target == base) return ScrollerOutcome::Blocked;
    }
  }
  apply(area, st, target, kind, snaps);
  return ScrollerOutcome::Moved;
}

bool ScrollManager::scrollChain(Frame* frame, dom::Node* start, UserScrollKind kind, KeyScroll key, double dx, double dy) {
  // Chrome (measured): a key animates for 9 frames whatever the distance; a pixel wheel delta applies at once, with its
  // scrollend in the same frame; a wheel notch animates by the inverse-delta rule.
  auto apply = [this](layout::ScrollableArea& area, ScrollerState& st, gfx::Point target, UserScrollKind k, bool snaps) {
    if (page_.settings().freezeAnimations || (k == UserScrollKind::WheelPrecise && !snaps)) {
      cancelAnimation(st);
      applyOffset(area, target, layout::ScrollType::User);
      finishIfIdle(st);
    } else {
      startAnimation(area, st, target, k == UserScrollKind::Key ? DurationBehavior::Constant : DurationBehavior::InverseDelta, true);
    }
  };
  for (int depth = 0; frame && depth < 16; ++depth) {
    if (!frame->hasLayoutView()) break;
    for (layout::ScrollableArea* area : scrollChainOf(*frame, start)) {
      ScrollerState* st = stateFor(*area, true);
      if (!st) continue;
      switch (scrollOne(*area, *st, kind, key, dx, dy, apply)) {
        case ScrollerOutcome::Moved: return true;
        case ScrollerOutcome::Blocked: return false;
        case ScrollerOutcome::NotMoved: break;
      }
    }
    // The viewport of an iframe passes what it cannot scroll to the document that holds the frame.
    if (!frame->parent() || !frame->owner()) break;
    start = frame->owner();
    frame = frame->parent();
  }
  return false;
}

// UI Events §3.6 wheel default action. Deltas in lines are 40px each.
bool ScrollManager::scrollByWheel(Frame& frame, gfx::Point position, double deltaX, double deltaY, bool precise, uint32_t modifiers) {
  if (!std::isfinite(deltaX) || !std::isfinite(deltaY) || (deltaX == 0 && deltaY == 0)) return false;
  if (!precise) {
    deltaX *= kPixelsPerLine;
    deltaY *= kPixelsPerLine;
  }
  // Shift does not turn the wheel sideways here: on macOS, the target platform, the system does that before the page sees the
  // delta (measured: shift + deltaY=40 scrolls 40px down, tests/probes/browser-scrolling/wheel.json).
  (void)modifiers;
  Frame* target = &frame;
  dom::Node* start = nullptr;
  gfx::Point at = position;
  for (int depth = 0; depth < 8; ++depth) {
    target->updateStyleAndLayout();
    if (!target->hasLayoutView()) break;
    paint::HitTestResult result;
    paint::HitTestRequest request;
    if (!paint::hitTest(target->layoutView(), gfx::LayoutPoint(gfx::LayoutUnit(at.x), gfx::LayoutUnit(at.y)), request, result)) {
      start = nullptr;
      break;
    }
    start = result.innerNode ? result.innerNode : result.innerElement;
    dom::Element* element = result.innerElement;
    Frame* child = nullptr;
    if (element)
      for (const auto& c : target->children())
        if (c->owner() && static_cast<dom::Element*>(c->owner()) == element) child = c.get();
    if (!child || !child->hasLayoutView()) break;
    const gfx::Point origin = child->ownerContentOrigin();
    at = gfx::Point(at.x - origin.x, at.y - origin.y);
    target = child;
    start = nullptr;
  }
  return scrollChain(target, start, precise ? UserScrollKind::WheelPrecise : UserScrollKind::WheelNotch, KeyScroll::LineDown,
                     deltaX, deltaY);
}

bool ScrollManager::scrollForKey(Frame& frame, dom::Element* focused, KeyScroll key) {
  frame.updateStyleAndLayout();
  if (!frame.hasLayoutView()) return false;
  return scrollChain(&frame, focused, UserScrollKind::Key, key, 0, 0);
}

}  // namespace web::browser
