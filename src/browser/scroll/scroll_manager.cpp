// CSSOM View §12 scrolling. Wave-0 subset (w0-webapi-browser); owner: browser-scroll.
#include "browser/scroll/scroll_manager.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/event_target.h"
#include "layout/layout_object.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser {

// CSSOM View §12.1 "perform a scroll": wave 0 always scrolls instantly (smooth scrolling is browser-scroll's).
void ScrollManager::scrollTo(layout::ScrollableArea& area, gfx::Point offset, ScrollBehavior) {
  gfx::Point before = area.scrollOffset();
  area.setScrollOffset(offset, layout::ScrollType::Programmatic);
  if (area.scrollOffset().x != before.x || area.scrollOffset().y != before.y) {
    if (dom::Node* node = area.box().node()) markScrolled(*node);
  }
}

void ScrollManager::scrollBy(layout::ScrollableArea& area, gfx::Point delta, ScrollBehavior behavior) {
  gfx::Point at = area.scrollOffset();
  scrollTo(area, gfx::Point(at.x + delta.x, at.y + delta.y), behavior);
}

void ScrollManager::scrollIntoView(dom::Element&, const ScrollIntoViewOptions&) {}

void ScrollManager::markScrolled(dom::EventTarget& target) {
  if (std::find(pendingScrollEvents_.begin(), pendingScrollEvents_.end(), &target) == pendingScrollEvents_.end())
    pendingScrollEvents_.push_back(&target);
}

// HTML §8.4 "run the scroll steps": for each pending target of this document, fire `scroll` (bubbling at the
// document for the viewport, not bubbling at elements).
void ScrollManager::runScrollSteps(dom::Document& document) {
  std::vector<RefPtr<dom::EventTarget>> targets;
  for (auto it = pendingScrollEvents_.begin(); it != pendingScrollEvents_.end();) {
    dom::EventTarget& t = **it;
    bool ours = t.isNode() && &static_cast<dom::Node&>(t).document() == &document;
    if (ours) {
      targets.push_back(*it);
      it = pendingScrollEvents_.erase(it);
    } else {
      ++it;
    }
  }
  for (auto& t : targets) t->dispatchSimpleEvent(AtomicString("scroll"), t.get() == &document);
}

void ScrollManager::tickAnimations(double) {}
void ScrollManager::applySnap(layout::ScrollableArea&) {}
void ScrollManager::applyScrollAnchoring(layout::ScrollableArea&) {}

}  // namespace web::browser
