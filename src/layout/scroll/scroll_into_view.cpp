// CSSOM View §6.6 "scroll an element into view" (and the matching scroll-margin / scroll-padding of CSS Scroll Snap 1
// §3-§4): for each scroll container between the element and the viewport, innermost first, compute the scroll offset that
// aligns the element's bounding border box with the container's scrollport, then move on with the element where that
// scroll left it. The plan is computed on the real scrollable areas (the next container needs the element where the scroll
// before put it) and the areas are put back; applying it instantly, or with an animation and scroll events, is the caller's.
#include <algorithm>
#include <cmath>

#include "dom/document.h"
#include "layout/cssom_view.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/scroll/cssom_internal.h"
#include "layout/scroll/scrollable_area.h"

namespace web::layout {

namespace {

using Align = ScrollIntoViewOptions::Align;

constexpr uint32_t kMapFlags = kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll;

// The bounding box of the object's pieces in viewport coordinates (empty pieces only count when all are empty).
std::optional<gfx::DoubleRect> targetRect(const LayoutObject& o) {
  std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(o, kMapFlags);
  if (quads.empty()) return std::nullopt;
  gfx::DoubleRect result;
  for (const gfx::DoubleQuad& q : quads) {
    gfx::DoubleRect r = q.boundingBox();
    if (result.isEmpty()) result = r;
    else if (!r.isEmpty()) result = result.uniteEvenIfEmpty(r);
  }
  return result;
}

// One axis of CSSOM View §6.6 steps "position": the change of the scroll offset that aligns the target interval
// [t0, t1] with the scrollport [p0, p1]. Coordinates run from the alignment's start edge to its end edge.
double alignDelta(Align align, double t0, double t1, double p0, double p1) {
  switch (align) {
    case Align::Start: return t0 - p0;
    case Align::End: return t1 - p1;
    case Align::Center: return (t0 + t1) / 2 - (p0 + p1) / 2;
    case Align::Nearest: break;
  }
  const double targetSize = t1 - t0, portSize = p1 - p0;
  if (t0 >= p0 && t1 <= p1) return 0;                    // already within the scrollport
  if (t0 < p0 && t1 > p1) return 0;                      // covers it, both edges outside
  if (t0 < p0 && targetSize < portSize) return t0 - p0;  // edge A outside, element smaller: align the start edges
  if (t1 > p1 && targetSize > portSize) return t0 - p0;  // edge B outside, element larger: align the start edges
  if (t0 < p0) return t1 - p1;                           // edge A outside, element larger: align the end edges
  return t1 - p1;                                        // edge B outside, element smaller: align the end edges
}

double resolveLength(const style::Length& l, double base) {
  return l.isSpecified() ? l.resolveFloat(static_cast<float>(base)) : 0.0;
}

// The physical axes the logical alignments of `scroller` map to, and whether the start edge is the high one.
struct AxisMapping {
  bool blockIsVertical = true;
  bool blockStartHigh = false;   // block-start is the bottom / right edge
  bool inlineStartHigh = false;  // inline-start is the right / bottom edge
};
AxisMapping axisMapping(const style::WritingDirectionMode& mode) {
  AxisMapping m;
  m.blockIsVertical = mode.isHorizontal();
  m.blockStartHigh = mode.isFlippedBlocks();
  m.inlineStartHigh = !mode.isLtr();
  return m;
}

}  // namespace

std::vector<ScrollIntoViewStep> planScrollIntoView(dom::Element& e, const ScrollIntoViewOptions& options) {
  std::vector<ScrollIntoViewStep> steps;
  LayoutObject* o = cssom::updatedLayoutObject(e);
  if (!o) return steps;
  struct Saved {
    ScrollableArea* area;
    gfx::Point offset;
  };
  std::vector<Saved> saved;
  // Scroll-margin of the target grows its box (CSS Scroll Snap 1 §4).
  const style::ComputedStyle& targetStyle = o->style();
  const bool fixed = o->isFixedPositioned();
  for (const LayoutBox* sc = o->containingBlock(); sc; sc = sc->containingBlock()) {
    ScrollableArea* area = sc->isView() || sc->isScrollContainer() ? sc->scrollableArea() : nullptr;
    if (!area) continue;
    if (sc->isView() && fixed) break;  // a fixed box does not move when the viewport scrolls
    std::optional<gfx::DoubleRect> target = targetRect(*o);
    if (!target) break;
    gfx::DoubleRect port;
    if (sc->isView()) {
      const auto& view = static_cast<const LayoutView&>(*sc);
      port = {0, 0, view.viewportSize().width.toDouble(), view.viewportSize().height.toDouble()};
    } else {
      const PhysicalBoxFragment* f = sc->firstFragment();
      if (!f) continue;
      port = mapLocalRectToAncestor(*sc, f->paddingBoxRect(), nullptr, kMapFlags).boundingBox();
    }
    const style::ComputedStyle& ss = sc->style();
    // scroll-padding insets the scrollport (auto = 0), scroll-margin outsets the target.
    const double pt = resolveLength(ss.scrollPaddingTop(), port.height), pr = resolveLength(ss.scrollPaddingRight(), port.width),
                 pb = resolveLength(ss.scrollPaddingBottom(), port.height), pl = resolveLength(ss.scrollPaddingLeft(), port.width);
    port = {port.x + pl, port.y + pt, std::max(0.0, port.width - pl - pr), std::max(0.0, port.height - pt - pb)};
    const double mt = resolveLength(targetStyle.scrollMarginTop(), 0), mr = resolveLength(targetStyle.scrollMarginRight(), 0),
                 mb = resolveLength(targetStyle.scrollMarginBottom(), 0), ml = resolveLength(targetStyle.scrollMarginLeft(), 0);
    gfx::DoubleRect t{target->x - ml, target->y - mt, target->width + ml + mr, target->height + mt + mb};

    const AxisMapping map = axisMapping(sc->isView() ? style::WritingDirectionMode{} : ss.writingDirection());
    // Horizontal axis uses the inline alignment when the block axis is vertical, and the other way round.
    const Align xAlign = map.blockIsVertical ? options.inlineAlign : options.block;
    const Align yAlign = map.blockIsVertical ? options.block : options.inlineAlign;
    const bool xHigh = map.blockIsVertical ? map.inlineStartHigh : map.blockStartHigh;
    const bool yHigh = map.blockIsVertical ? map.blockStartHigh : map.inlineStartHigh;
    // Flip an axis whose start edge is the high one so every computation runs start to end.
    auto delta = [](Align a, bool high, double t0, double t1, double p0, double p1) {
      if (!high) return alignDelta(a, t0, t1, p0, p1);
      return -alignDelta(a, -t1, -t0, -p1, -p0);
    };
    const double dx = delta(xAlign, xHigh, t.x, t.right(), port.x, port.right());
    const double dy = delta(yAlign, yHigh, t.y, t.bottom(), port.y, port.bottom());

    saved.push_back({area, area->scrollOffset()});
    area->setScrollOffset({area->scrollOffset().x + static_cast<float>(dx), area->scrollOffset().y + static_cast<float>(dy)},
                          ScrollType::Programmatic);
    steps.push_back({area, area->scrollOffset()});
    if (options.container == ScrollIntoViewOptions::Container::Nearest) break;
  }
  for (auto it = saved.rbegin(); it != saved.rend(); ++it) it->area->setScrollOffset(it->offset, ScrollType::Programmatic);
  return steps;
}

void scrollIntoView(dom::Element& e, const ScrollIntoViewOptions& options) {
  for (const ScrollIntoViewStep& step : planScrollIntoView(e, options))
    step.area->setScrollOffset(step.offset, ScrollType::Programmatic);
}

}  // namespace web::layout
