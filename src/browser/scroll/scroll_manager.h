// ScrollManager (docs/design/browser.md §7): programmatic scrolling of the viewport and of scroll containers,
// scroll-behavior: smooth animations over frames, scrollIntoView, CSS Scroll Snap 1, CSS Scroll Anchoring 1, and the
// scroll/scrollend events of "update the rendering" (ARCHITECTURE.md §8.4 step 5). Owner after wave 0: browser-scroll.
// Wave 0: instant scrolling through layout::ScrollableArea is real; smooth scrolling is instant, snap and anchoring
// are no-ops, and scroll events are queued per document and fired by runScrollSteps.
#pragma once

#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/geometry.h"

namespace web::dom {
class Document;
class Element;
class EventTarget;
}  // namespace web::dom
namespace web::layout {
class ScrollableArea;
}

namespace web::browser {

class Page;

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

class ScrollManager {
 public:
  explicit ScrollManager(Page& page) : page_(page) {}
  void scrollTo(layout::ScrollableArea&, gfx::Point offset, ScrollBehavior);
  void scrollBy(layout::ScrollableArea&, gfx::Point delta, ScrollBehavior);
  void scrollIntoView(dom::Element&, const ScrollIntoViewOptions&);
  // §8.4 step 5: fires the pending `scroll` (and `scrollend`) events of `document`'s scrollers.
  void runScrollSteps(dom::Document&);
  void tickAnimations(double timeMs);  // smooth scrolling
  void applySnap(layout::ScrollableArea&);
  void applyScrollAnchoring(layout::ScrollableArea&);
  // Records that `target` (an element, or the document for the viewport) scrolled during this frame.
  void markScrolled(dom::EventTarget& target);

 private:
  Page& page_;
  std::vector<RefPtr<dom::EventTarget>> pendingScrollEvents_;
};

}  // namespace web::browser
