#include "browser/scroll/scroll_util.h"

#include <algorithm>
#include <cmath>

#include "browser/frame.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser::scroll {

Frame* frameOfDocument(dom::Document& document) {
  Window* window = defaultView(document);
  return window ? window->frame() : nullptr;
}
Frame* frameOf(dom::Node& node) { return frameOfDocument(node.document()); }

dom::Node* nodeOf(const layout::ScrollableArea& area) {
  const layout::LayoutBox& box = area.box();
  if (box.isView()) return &static_cast<const layout::LayoutView&>(box).document();
  return box.node();
}

layout::ScrollableArea* areaOf(dom::Node& node) {
  if (node.isDocumentNode()) {
    Frame* frame = frameOfDocument(static_cast<dom::Document&>(node));
    if (!frame || !frame->hasLayoutView()) return nullptr;
    return &frame->layoutView().viewportScroller();
  }
  layout::LayoutObject* o = node.layoutObject();
  if (!o || !o->isBox()) return nullptr;
  return static_cast<layout::LayoutBox*>(o)->scrollableArea();
}

bool isViewport(const layout::ScrollableArea& area) { return area.box().isView(); }
dom::Document* documentOf(const layout::ScrollableArea& area) {
  return area.box().isView() ? &static_cast<const layout::LayoutView&>(area.box()).document() : nullptr;
}

const style::ComputedStyle& currentStyle(const layout::LayoutObject& o) {
  if (o.node() && o.node()->isElementNode() && o.node()->layoutObject() == &o) {
    const auto& s = static_cast<const dom::Element*>(o.node())->computedStyle();
    if (s) return *s;
  }
  return o.style();
}

const style::ComputedStyle* scrollerStyle(const layout::ScrollableArea& area) {
  if (!area.box().isView()) return &currentStyle(area.box());
  dom::Element* root = static_cast<const layout::LayoutView&>(area.box()).document().documentElement();
  return root && root->layoutObject() ? &currentStyle(*root->layoutObject()) : nullptr;
}

const style::ComputedStyle* viewportOverflowStyle(dom::Document& document) {
  dom::Element* root = document.documentElement();
  if (!root || !root->layoutObject()) return nullptr;
  const style::ComputedStyle* style = &currentStyle(*root->layoutObject());
  if (style->overflowX() == style::EOverflow::Visible && style->overflowY() == style::EOverflow::Visible) {
    dom::Element* body = document.body();
    if (body && body->parentNode() == root && body->layoutObject()) style = &currentStyle(*body->layoutObject());
  }
  return style;
}

gfx::DoubleRect portInViewport(const layout::ScrollableArea& area) {
  const layout::LayoutBox& box = area.box();
  if (box.isView()) {
    gfx::LayoutSize size = static_cast<const layout::LayoutView&>(box).viewportSize();
    return {0, 0, size.width.toDouble(), size.height.toDouble()};
  }
  const layout::PhysicalBoxFragment* f = box.firstFragment();
  if (!f) return {};
  return layout::mapLocalRectToAncestor(box, f->paddingBoxRect(), nullptr, layout::kIncludeScroll).boundingBox();
}

std::optional<gfx::DoubleRect> boundsInContent(const layout::LayoutObject& object, const layout::ScrollableArea& area) {
  std::vector<gfx::DoubleQuad> quads = layout::mapLocalQuadsToViewport(object, layout::kIncludeScroll);
  if (quads.empty()) return std::nullopt;
  gfx::DoubleRect result = quads[0].boundingBox();
  for (size_t i = 1; i < quads.size(); ++i) result = result.uniteEvenIfEmpty(quads[i].boundingBox());
  const gfx::DoubleRect port = portInViewport(area);
  const gfx::Point offset = area.scrollOffset();
  result.move(-port.x + offset.x, -port.y + offset.y);
  return result;
}

std::optional<gfx::DoubleRect> boundsInPort(const layout::LayoutObject& object, const layout::ScrollableArea& area) {
  std::optional<gfx::DoubleRect> r = boundsInContent(object, area);
  if (!r) return std::nullopt;
  r->move(-area.scrollOffset().x, -area.scrollOffset().y);
  return r;
}

layout::LayoutBox* scrollContainerOf(const layout::LayoutObject& object) {
  for (layout::LayoutBox* b = object.containingBlock(); b; b = b->containingBlock()) {
    if (b->scrollableArea()) return b;
    if (b == &object) break;
  }
  return nullptr;
}

bool userScrollable(const layout::ScrollableArea& area, bool horizontal) {
  const style::ComputedStyle* s = nullptr;
  if (const layout::LayoutView* view = area.box().isView() ? static_cast<const layout::LayoutView*>(&area.box()) : nullptr)
    s = viewportOverflowStyle(view->document());
  else
    s = &currentStyle(area.box());
  if (!s) return false;
  style::EOverflow o = horizontal ? s->overflowX() : s->overflowY();
  if (area.box().isView()) return o != style::EOverflow::Hidden && o != style::EOverflow::Clip;  // visible = auto for the viewport
  return o == style::EOverflow::Auto || o == style::EOverflow::Scroll;
}

bool canScroll(const layout::ScrollableArea& area, bool horizontal, int direction) {
  const gfx::Point at = area.scrollOffset(), lo = area.minimumScrollOffset(), hi = area.maximumScrollOffset();
  const float v = horizontal ? at.x : at.y, mn = horizontal ? lo.x : lo.y, mx = horizontal ? hi.x : hi.y;
  return direction > 0 ? v < mx : v > mn;
}

bool layoutIsClean(Frame& frame) {
  dom::Document* doc = frame.document();
  if (!doc || !frame.hasLayoutView()) return false;
  const layout::LayoutView& view = frame.layoutView();
  return !doc->needsStyleRecalc() && !doc->needsLayoutTreeUpdate() && !view.needsLayout() && !view.childNeedsLayout();
}

gfx::Point clampOffset(const layout::ScrollableArea& area, gfx::Point p) {
  if (!std::isfinite(p.x)) p.x = 0;
  if (!std::isfinite(p.y)) p.y = 0;
  const gfx::Point lo = area.minimumScrollOffset(), hi = area.maximumScrollOffset();
  return {std::clamp(std::round(p.x), lo.x, hi.x), std::clamp(std::round(p.y), lo.y, hi.y)};
}

}  // namespace web::browser::scroll
