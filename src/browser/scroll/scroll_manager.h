// ScrollManager (docs/design/browser.md §7): programmatic scrolling of the viewport and of scroll containers, the smooth
// scrolling animation of `scroll-behavior: smooth` and of keyboard and wheel input, scrollIntoView and fragment scrolling,
// CSS Scroll Snap 1, CSS Scroll Anchoring 1, wheel and keyboard scrolling with scroll chaining and overscroll-behavior, and
// the scroll/scrollend events of "update the rendering" (ARCHITECTURE.md §8.4 step 5). Owner: browser-scrolling.
//
// Where it runs in the rendering lifecycle: every scroll goes through scrollTo/scrollBy (script, scrollIntoView, fragment
// navigation), scrollByWheel or scrollForKey (the EventHandler's default actions), or tickAnimations (frames). Step 5 of
// "update the rendering" (runScrollSteps) advances the animations of the document, lets anchoring and snapping react to the
// layout done since the last frame, and then fires the pending events. willLayout/didLayout are the exact hooks around a layout
// (Blink's NotifyBeforeLayout / the adjustment after it); until Frame::runLayout calls them, the work they do is done at
// the start of the next rendering update instead, one frame late.
#pragma once

#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/ref_counted.h"
#include "browser/scroll/scroll_animation.h"
#include "gfx/geometry.h"
#include "layout/layout_types.h"

namespace web::dom {
class Document;
class Element;
class EventTarget;
class Node;
}  // namespace web::dom
namespace web::layout {
class ScrollableArea;
}

namespace web::browser {

class Frame;
class Page;
struct ScrollerState;

enum class ScrollBehavior : uint8_t { Auto, Instant, Smooth };
enum class ScrollLogicalPosition : uint8_t { Start, Center, End, Nearest };

// CSSOM View §12.1 ScrollToOptions (also used by scrollBy).
struct ScrollToOptions {
  std::optional<double> left, top;
  ScrollBehavior behavior = ScrollBehavior::Auto;
};
struct ScrollIntoViewOptions {
  ScrollBehavior behavior = ScrollBehavior::Auto;
  ScrollLogicalPosition block = ScrollLogicalPosition::Start;
  ScrollLogicalPosition inlinePosition = ScrollLogicalPosition::Nearest;  // IDL "inline"
};

// The scrolling keys of a focused page (UI Events key values): the arrows scroll a line, Page Up/Down and Space a page.
enum class KeyScroll : uint8_t { LineUp, LineDown, LineLeft, LineRight, PageUp, PageDown, Home, End };

// How a user scroll arrives: precise (pixel) wheel deltas apply at once, unless the container snaps; wheel notches (lines)
// and keys animate.
enum class UserScrollKind : uint8_t { WheelPrecise, WheelNotch, Key };

// Event targets waiting for their scroll or scrollend event, once each, in the order they were queued.
struct PendingTargets {
  std::vector<RefPtr<dom::EventTarget>> list;
  std::unordered_set<const dom::EventTarget*> set;
  bool add(dom::EventTarget&);
  void rebuild();
};

class ScrollManager {
 public:
  explicit ScrollManager(Page& page);
  ~ScrollManager();
  ScrollManager(const ScrollManager&) = delete;
  ScrollManager& operator=(const ScrollManager&) = delete;

  // --- programmatic scrolling (CSSOM View §12.2 "perform a scroll") ---------------------------------------------------
  // Scrolls `area` to `offset` (clamped to the scrollable range, whole pixels). `behavior` auto means the scroll-behavior of
  // the scroll container (the root element's for the viewport); smooth animates over the next frames. The target is moved to
  // a snap position when the container snaps (CSS Scroll Snap 1 §6.1). Instant scrolls cancel a running animation.
  void scrollTo(layout::ScrollableArea&, gfx::Point offset, ScrollBehavior);
  // scrollBy snaps only among the positions past the current one in the direction of the delta (CSS Scroll Snap 1 §6.1).
  void scrollBy(layout::ScrollableArea&, gfx::Point delta, ScrollBehavior);
  // CSSOM View §6.6 "scroll an element into view": the alignment plan comes from layout::planScrollIntoView, each scroll
  // container on the way is scrolled with the given behavior.
  void scrollIntoView(dom::Element&, const ScrollIntoViewOptions&);
  // HTML §7.4.6.3 "scroll to the fragment": the indicated element is scrolled to the start of the viewport (block start, inline
  // nearest, honouring scroll-margin and scroll-padding); a null target scrolls to the top of the document.
  void scrollToFragment(dom::Document&, dom::Element* indicated, ScrollBehavior = ScrollBehavior::Instant);

  // --- user input defaults (the EventHandler calls these when a wheel or key event was not cancelled) -------------------
  // Scrolls what is under `position` (CSS px in the frame's viewport) by the wheel deltas (UI Events: positive deltaY scrolls
  // down): the innermost scroll container that can move takes the delta, what it cannot use chains to its ancestors (and out
  // of an iframe) unless `overscroll-behavior` stops it. Non-precise deltas are lines of 40px. True when something moved.
  bool scrollByWheel(Frame&, gfx::Point position, double deltaX, double deltaY, bool precise, uint32_t modifiers);
  // The default action of an arrow, Page Up/Down, Home, End or Space key: scrolls the scroll container of `focused` (the
  // viewport without focus) and chains like the wheel.
  bool scrollForKey(Frame&, dom::Element* focused, KeyScroll key);
  // The compositor scrolled the frame's viewport by `delta` (docs/design/compositor.md §5): a user scroll applied at the start
  // of the rendering update, so `scroll` fires in this update's scroll steps. A running animation of the viewport stops (the
  // user took over). Unlike the other scrolls it does not mark the painted content stale: the compositor's layers already
  // show it. True when the offset changed.
  bool scrollFromCompositor(Frame&, gfx::Point delta);

  // --- rendering lifecycle --------------------------------------------------------------------------------------------
  // §8.4 step 5: advances the animations of `document`, applies pending anchoring and re-snapping, then fires the pending
  // `scroll` events and after them the `scrollend` events of the document's scrollers.
  void runScrollSteps(dom::Document&);
  void tickAnimations(double timeMs);  // all documents, at loop time `timeMs`
  void willLayout(Frame&);             // before Frame lays out: anchors are chosen and their positions recorded
  void didLayout(Frame&);              // after layout: anchoring adjusts the scroll offsets, snap containers re-snap
  // Re-snaps `area` to the snap position closest to where it is (CSS Scroll Snap 1 §6.3), instantly.
  void applySnap(layout::ScrollableArea&);
  // Adjusts `area` so that its anchor node keeps its place after a layout (CSS Scroll Anchoring 1 §2.4).
  void applyScrollAnchoring(layout::ScrollableArea&);
  // Records that `target` (an element, or the document for the viewport) scrolled during this frame.
  void markScrolled(dom::EventTarget& target);

  bool isAnimating(const layout::ScrollableArea&) const;
  // Whether the manager is waiting for frames (a running animation, an event yet to fire).
  bool hasPendingWork() const;

 private:
  void performScroll(layout::ScrollableArea&, gfx::Point offset, ScrollBehavior, bool directional);
  ScrollerState* stateFor(dom::Node&, bool create);
  ScrollerState* stateFor(const layout::ScrollableArea&, bool create);
  ScrollBehavior resolveBehavior(const layout::ScrollableArea&, ScrollBehavior) const;
  bool applyOffset(layout::ScrollableArea&, gfx::Point, layout::ScrollType);
  void startAnimation(layout::ScrollableArea&, ScrollerState&, gfx::Point target, DurationBehavior, bool user);
  void cancelAnimation(ScrollerState&);
  void finishIfIdle(ScrollerState&);
  void queueScrollEnd(dom::EventTarget&);
  void requestFrame(dom::Node&);
  void tickState(ScrollerState&, double nowMs);
  void maintain(Frame&);
  void pruneDead();
  void discoverSnapContainers(Frame&);
  void resnap(layout::ScrollableArea&, ScrollerState&, const void* layout);
  void adjustAnchor(layout::ScrollableArea&, ScrollerState&);
  // The scroll chain from the scroll container of `start` outwards (through iframes): the first scroller that moves takes the
  // delta; one that cannot move but has overscroll-behavior other than auto ends the chain.
  bool scrollChain(Frame*, dom::Node* start, UserScrollKind, KeyScroll, double dx, double dy);

  Page& page_;
  PendingTargets pendingScrollEvents_, pendingScrollEndEvents_;
  std::vector<std::unique_ptr<ScrollerState>> states_;
  std::unordered_map<const dom::Node*, ScrollerState*> index_;  // states_ by node
  size_t pruneAt_ = 64;
};

}  // namespace web::browser
