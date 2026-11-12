// Glue for src/layout/manifests/cssom_view.json (see layout_glue.h).
#include "bindings/custom/layout/layout_glue.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "base/json.h"
#include "browser/frame.h"
#include "browser/page.h"
#include "browser/window.h"
#include "dom/document.h"
#include "layout/cssom_view.h"
#include "layout/scroll/scrollable_area.h"

namespace web::bindings::layoutglue {

namespace {

// CSSOM View §6 "long" attributes are integers (WebIDL conversion of the rounded value; never out of range here).
int32_t toLong(double v) {
  if (!std::isfinite(v)) return 0;
  return static_cast<int32_t>(std::clamp(v, static_cast<double>(std::numeric_limits<int32_t>::min()),
                                         static_cast<double>(std::numeric_limits<int32_t>::max())));
}

browser::Frame* frameOf(dom::Element& e) {
  browser::Window* w = browser::defaultView(e.document());
  return w ? w->frame() : nullptr;
}

// Promise<ScrollResult>: settled at once (smooth scrolling reports completion through the scroll events).
RefPtr<Promise> scrollFinished() {
  JsonValue result = JsonValue::object();
  result.set("interrupted", JsonValue(false));
  return Promise::resolved(PromiseValue(std::move(result)));
}

// Scrolls through browser's ScrollManager when the document has a page (scroll events, smooth behaviour), directly otherwise.
void applyScroll(dom::Element& e, layout::ScrollableArea& area, gfx::Point target, browser::ScrollBehavior behavior) {
  if (browser::Frame* frame = frameOf(e)) {
    frame->page().scrollManager().scrollTo(area, target, behavior);
    frame->scheduleRenderingUpdate();
  } else {
    area.setScrollOffset(target, layout::ScrollType::Programmatic);
  }
}

double finite(double v) { return std::isfinite(v) ? v : 0.0; }

RefPtr<Promise> scrollToImpl(dom::Element& e, const browser::ScrollToOptions& o, bool relative) {
  layout::ScrollableArea* area = layout::scrollingAreaFor(e);
  if (!area) return scrollFinished();
  gfx::Point p = area->scrollOffset();
  if (relative) {
    p.x += static_cast<float>(o.left ? finite(*o.left) : 0);
    p.y += static_cast<float>(o.top ? finite(*o.top) : 0);
  } else {
    if (o.left) p.x = static_cast<float>(finite(*o.left));
    if (o.top) p.y = static_cast<float>(finite(*o.top));
  }
  applyScroll(e, *area, p, o.behavior);
  return scrollFinished();
}

layout::ScrollIntoViewOptions::Align toAlign(ScrollLogicalPosition p) {
  using A = layout::ScrollIntoViewOptions::Align;
  switch (p) {
    case ScrollLogicalPosition::Start: return A::Start;
    case ScrollLogicalPosition::Center: return A::Center;
    case ScrollLogicalPosition::End: return A::End;
    case ScrollLogicalPosition::Nearest: break;
  }
  return A::Nearest;
}

}  // namespace

RefPtr<dom::DOMRectList> getClientRects(dom::Element& e) { return layout::getClientRects(e); }
RefPtr<dom::DOMRect> getBoundingClientRect(dom::Element& e) { return layout::getBoundingClientRect(e); }
RefPtr<dom::DOMRectList> getClientRects(dom::Range& r) { return layout::rangeGetClientRects(r); }
RefPtr<dom::DOMRect> getBoundingClientRect(dom::Range& r) { return layout::rangeGetBoundingClientRect(r); }
bool checkVisibility(dom::Element& e, const layout::CheckVisibilityOptions& o) { return layout::checkVisibility(e, o); }

// CSSOM View §6.4 scrollIntoView(arg): true is {block: start}, false is {block: end}; the plan comes from layout.
RefPtr<Promise> scrollIntoView(dom::Element& e, const std::variant<bool, ScrollIntoViewOptions>& arg) {
  ScrollIntoViewOptions o;
  if (const bool* b = std::get_if<bool>(&arg)) o.block = *b ? ScrollLogicalPosition::Start : ScrollLogicalPosition::End;
  else o = std::get<ScrollIntoViewOptions>(arg);
  layout::ScrollIntoViewOptions lo;
  lo.block = toAlign(o.block);
  lo.inlineAlign = toAlign(o.inlinePosition);
  lo.container = o.container == ScrollIntoViewContainer::Nearest ? layout::ScrollIntoViewOptions::Container::Nearest
                                                                  : layout::ScrollIntoViewOptions::Container::All;
  for (const layout::ScrollIntoViewStep& step : layout::planScrollIntoView(e, lo))
    applyScroll(e, *step.area, step.offset, o.behavior);
  return scrollFinished();
}

RefPtr<Promise> scroll(dom::Element& e, const browser::ScrollToOptions& o) { return scrollToImpl(e, o, false); }
RefPtr<Promise> scroll(dom::Element& e, double x, double y) {
  return scrollToImpl(e, browser::ScrollToOptions{x, y, browser::ScrollBehavior::Auto}, false);
}
RefPtr<Promise> scrollTo(dom::Element& e, const browser::ScrollToOptions& o) { return scrollToImpl(e, o, false); }
RefPtr<Promise> scrollTo(dom::Element& e, double x, double y) { return scroll(e, x, y); }
RefPtr<Promise> scrollBy(dom::Element& e, const browser::ScrollToOptions& o) { return scrollToImpl(e, o, true); }
RefPtr<Promise> scrollBy(dom::Element& e, double x, double y) {
  return scrollToImpl(e, browser::ScrollToOptions{x, y, browser::ScrollBehavior::Auto}, true);
}

double scrollTop(dom::Element& e) { return layout::scrollTop(e); }
double scrollLeft(dom::Element& e) { return layout::scrollLeft(e); }
// Setting scrollTop/scrollLeft is scroll() with the other coordinate kept and the instant behaviour (§6.4).
void setScrollTop(dom::Element& e, double v) {
  scrollToImpl(e, browser::ScrollToOptions{std::nullopt, v, browser::ScrollBehavior::Instant}, false);
}
void setScrollLeft(dom::Element& e, double v) {
  scrollToImpl(e, browser::ScrollToOptions{v, std::nullopt, browser::ScrollBehavior::Instant}, false);
}
int32_t scrollWidth(dom::Element& e) { return toLong(layout::scrollWidth(e)); }
int32_t scrollHeight(dom::Element& e) { return toLong(layout::scrollHeight(e)); }
int32_t clientTop(dom::Element& e) { return toLong(layout::clientTop(e)); }
int32_t clientLeft(dom::Element& e) { return toLong(layout::clientLeft(e)); }
int32_t clientWidth(dom::Element& e) { return toLong(layout::clientWidth(e)); }
int32_t clientHeight(dom::Element& e) { return toLong(layout::clientHeight(e)); }
double currentCSSZoom(dom::Element& e) { return layout::currentCSSZoom(e); }

dom::Element* offsetParent(dom::Element& e) { return layout::offsetParent(e); }
int32_t offsetTop(dom::Element& e) { return toLong(layout::offsetTop(e)); }
int32_t offsetLeft(dom::Element& e) { return toLong(layout::offsetLeft(e)); }
int32_t offsetWidth(dom::Element& e) { return toLong(layout::offsetWidth(e)); }
int32_t offsetHeight(dom::Element& e) { return toLong(layout::offsetHeight(e)); }

dom::Element* scrollingElement(dom::Document& d) { return layout::scrollingElement(d); }

}  // namespace web::bindings::layoutglue
