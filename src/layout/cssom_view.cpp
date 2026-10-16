// CSSOM View geometry (CSSOM View §6-§7) and resolved values (CSSOM §9). Created by w0-layout; owned afterwards by
// layout-block-sizing.
#include "layout/cssom_view.h"

#include "layout/fragment/physical_fragment.h"
#include <cmath>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed/computed_value.h"

namespace web::layout {

namespace {

LayoutObject* updatedLayoutObject(dom::Element& e) {
  e.document().updateStyleAndLayoutIfNeeded();
  return e.isConnected() ? e.layoutObject() : nullptr;
}

const LayoutBox* asBox(const LayoutObject* o) { return o && o->isBox() ? static_cast<const LayoutBox*>(o) : nullptr; }

bool isHTMLTag(const dom::Element& e, const char* name) {
  return e.isHTMLElement() && e.localName() == AtomicString(name);
}

// CSSOM View §6: the root element (standards mode) or body (quirks mode) scrolls the viewport.
bool scrollsViewport(const dom::Element& e) {
  const dom::Document& d = e.document();
  return d.inQuirksMode() ? &e == d.body() : &e == d.documentElement();
}

ScrollableArea* scrollableAreaFor(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o) return nullptr;
  if (scrollsViewport(e)) return &o->view().viewportScroller();
  const LayoutBox* box = asBox(o);
  return box && box->isScrollContainer() ? box->scrollableArea() : nullptr;
}

RefPtr<dom::DOMRect> toDOMRect(const gfx::DoubleRect& r) { return dom::DOMRect::create(r.x, r.y, r.width, r.height); }

// CSSOM View §6.4 getBoundingClientRect: the union of the non-empty client rects (the first one when all are empty).
RefPtr<dom::DOMRect> boundingRectOf(const std::vector<gfx::DoubleQuad>& quads) {
  if (quads.empty()) return dom::DOMRect::create();
  std::optional<gfx::DoubleRect> united;
  for (const gfx::DoubleQuad& q : quads) {
    gfx::DoubleRect r = q.boundingBox();
    if (r.width <= 0 && r.height <= 0) continue;
    united = united ? united->uniteEvenIfEmpty(r) : r;
  }
  return toDOMRect(united ? *united : quads.front().boundingBox());
}

RefPtr<dom::DOMRectList> rectListOf(const std::vector<gfx::DoubleQuad>& quads) {
  std::vector<RefPtr<dom::DOMRect>> rects;
  for (const gfx::DoubleQuad& q : quads) rects.push_back(toDOMRect(q.boundingBox()));
  return dom::DOMRectList::create(std::move(rects));
}

// Border-box rect of the object's first fragment in root coordinates, untransformed and unscrolled (offset*).
std::optional<PhysicalRect> firstBorderBoxInRoot(const LayoutObject& o) {
  if (const LayoutBox* box = asBox(&o)) {
    const PhysicalBoxFragment* f = box->firstFragment();
    if (!f) return std::nullopt;
    return PhysicalRect{fragmentOffsetInRoot(*box, 0), f->size()};
  }
  std::span<const InlineFragmentRef> refs = o.isText() ? static_cast<const LayoutText&>(o).fragmentRefs()
                                          : o.isInline() ? static_cast<const LayoutInline&>(o).fragmentRefs()
                                                         : std::span<const InlineFragmentRef>();
  std::optional<PhysicalRect> united;
  for (const InlineFragmentRef& ref : refs) {
    PhysicalRect r;
    if (!resolveInlineFragmentRef(ref, &r)) continue;
    r = r.moved(fragmentOffsetInRoot(*ref.containingBox, ref.fragmentIndex));
    if (united) united->uniteEvenIfEmpty(r); else united = r;
  }
  return united;
}

// CSSOM §9 resolved values that need layout (used width/height, margins, padding, insets, transform matrices, grid
// tracks). Wave-0 stub: style serializes computed values; layout-block-sizing (and layout-grid for tracks) fill it in.
class LayoutResolvedValueProvider final : public style::ResolvedValueProvider {
 public:
  std::optional<String> resolvedValue(dom::Element&, dom::Element::PseudoId, css::PropertyId,
                                      const style::ComputedStyle&) override {
    return std::nullopt;
  }
};

}  // namespace

void installResolvedValueProvider() {
  static LayoutResolvedValueProvider provider;
  style::setResolvedValueProvider(&provider);
}

RefPtr<dom::DOMRect> getBoundingClientRect(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  return o ? boundingRectOf(mapLocalQuadsToViewport(*o)) : dom::DOMRect::create();
}

RefPtr<dom::DOMRectList> getClientRects(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  return rectListOf(o ? mapLocalQuadsToViewport(*o) : std::vector<gfx::DoubleQuad>());
}

// CSSOM View §6.5 Range.getClientRects / getBoundingClientRect. Wave-0 stub (no rects); layout-block-sizing builds
// them from textQuads() and element border boxes as Blink's Range::GetBorderAndTextQuads.
RefPtr<dom::DOMRect> rangeGetBoundingClientRect(dom::Range&) { return dom::DOMRect::create(); }
RefPtr<dom::DOMRectList> rangeGetClientRects(dom::Range&) { return dom::DOMRectList::create(); }

// CSSOM View §7 offsetParent.
dom::Element* offsetParent(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o || o->isDocumentElement() || isHTMLTag(e, "body") || o->style().position() == style::EPosition::Fixed)
    return nullptr;
  const bool positioned = o->style().position() != style::EPosition::Static;
  for (dom::Element* a = dom::FlatTreeTraversal::parentElement(e); a; a = dom::FlatTreeTraversal::parentElement(*a)) {
    const LayoutObject* ao = a->layoutObject();
    if (!ao) continue;
    if (ao->style().position() != style::EPosition::Static || isHTMLTag(*a, "body") ||
        (!positioned && (isHTMLTag(*a, "td") || isHTMLTag(*a, "th") || isHTMLTag(*a, "table"))))
      return a;
  }
  return nullptr;
}

// Offset of the element's border box from its offsetParent's padding edge (from the ICB when that is null or body).
static PhysicalOffset offsetFromParent(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o) return {};
  std::optional<PhysicalRect> r = firstBorderBoxInRoot(*o);
  if (!r) return {};
  PhysicalOffset off = r->offset;
  dom::Element* parent = offsetParent(e);
  if (parent && !isHTMLTag(*parent, "body") && parent->layoutObject()) {
    if (std::optional<PhysicalRect> pr = firstBorderBoxInRoot(*parent->layoutObject())) off -= pr->offset;
    if (const LayoutBox* pb = asBox(parent->layoutObject())) {
      PhysicalBoxStrut b = pb->borderWidths();
      off -= PhysicalOffset{b.left, b.top};
    }
  }
  return off;
}

double offsetTop(dom::Element& e) { return offsetFromParent(e).top.round(); }
double offsetLeft(dom::Element& e) { return offsetFromParent(e).left.round(); }

static std::optional<PhysicalRect> borderBoxInRoot(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  return o ? firstBorderBoxInRoot(*o) : std::nullopt;
}
double offsetWidth(dom::Element& e) {
  std::optional<PhysicalRect> r = borderBoxInRoot(e);
  return r ? gfx::snapSizeToPixel(r->width(), r->x()) : 0;
}
double offsetHeight(dom::Element& e) {
  std::optional<PhysicalRect> r = borderBoxInRoot(e);
  return r ? gfx::snapSizeToPixel(r->height(), r->y()) : 0;
}

// CSSOM View §7 client*: border widths, and the padding box minus scrollbars (the viewport for the scrolling
// element); inline boxes report 0.
static const PhysicalBoxFragment* blockFragment(dom::Element& e) {
  const LayoutBox* box = asBox(updatedLayoutObject(e));
  return box && !box->isInline() ? box->firstFragment() : nullptr;
}
double clientTop(dom::Element& e) { return blockFragment(e) ? blockFragment(e)->borders().top.round() : 0; }
double clientLeft(dom::Element& e) { return blockFragment(e) ? blockFragment(e)->borders().left.round() : 0; }
double clientWidth(dom::Element& e) {
  const PhysicalBoxFragment* f = blockFragment(e);
  if (f && scrollsViewport(e)) return e.layoutObject()->view().viewportSize().width.toInt();
  return f ? f->paddingBoxRect().width().toInt() : 0;
}
double clientHeight(dom::Element& e) {
  const PhysicalBoxFragment* f = blockFragment(e);
  if (f && scrollsViewport(e)) return e.layoutObject()->view().viewportSize().height.toInt();
  return f ? f->paddingBoxRect().height().toInt() : 0;
}

double scrollTop(dom::Element& e) {
  ScrollableArea* a = scrollableAreaFor(e);
  return a ? a->scrollOffset().y : 0;
}
double scrollLeft(dom::Element& e) {
  ScrollableArea* a = scrollableAreaFor(e);
  return a ? a->scrollOffset().x : 0;
}
void setScrollTop(dom::Element& e, double v) { scrollTo(e, {std::nullopt, v}); }
void setScrollLeft(dom::Element& e, double v) { scrollTo(e, {v, std::nullopt}); }

static PhysicalRect scrollingArea(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o) return {};
  if (scrollsViewport(e)) return o->view().documentRectPhysical();
  const LayoutBox* box = asBox(o);
  const PhysicalBoxFragment* f = box ? box->firstFragment() : nullptr;
  if (!f || box->isInline()) return {};
  if (box->scrollableArea()) return box->scrollableArea()->scrollableOverflowRect();
  PhysicalRect r = f->scrollableOverflow();
  r.uniteEvenIfEmpty(f->paddingBoxRect());
  return r.moved(-f->paddingBoxRect().offset);
}

double scrollWidth(dom::Element& e) { return gfx::snapSizeToPixel(scrollingArea(e).right(), LayoutUnit()); }
double scrollHeight(dom::Element& e) { return gfx::snapSizeToPixel(scrollingArea(e).bottom(), LayoutUnit()); }

void scrollTo(dom::Element& e, const ScrollToOptions& o) {
  ScrollableArea* a = scrollableAreaFor(e);
  if (!a) return;
  gfx::Point p = a->scrollOffset();
  if (o.left && std::isfinite(*o.left)) p.x = static_cast<float>(*o.left);
  if (o.top && std::isfinite(*o.top)) p.y = static_cast<float>(*o.top);
  a->setScrollOffset(p, ScrollType::Programmatic);
}

void scrollBy(dom::Element& e, const ScrollToOptions& o) {
  ScrollableArea* a = scrollableAreaFor(e);
  if (!a) return;
  ScrollToOptions abs = o;
  abs.left = a->scrollOffset().x + (o.left && std::isfinite(*o.left) ? *o.left : 0);
  abs.top = a->scrollOffset().y + (o.top && std::isfinite(*o.top) ? *o.top : 0);
  scrollTo(e, abs);
}

// CSSOM View §6.6 "scroll an element into view". Wave-0 stub; layout-block-sizing implements it on the mapper.
void scrollIntoView(dom::Element& e, const ScrollIntoViewOptions&) { updatedLayoutObject(e); }

// CSSOM View §6.1 checkVisibility().
bool checkVisibility(dom::Element& e, const CheckVisibilityOptions& options) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o) return false;
  if ((options.checkVisibilityCSS || options.visibilityProperty) &&
      o->style().visibility() != style::EVisibility::Visible)
    return false;
  if (options.checkOpacity || options.opacityProperty)
    for (const LayoutObject* a = o; a && !a->isView(); a = a->parent())
      if (a->style().opacity() == 0) return false;
  return true;
}

// CSSOM View §9 getBoxQuads (optional, unshipped in Chrome). Wave-0 stub.
std::vector<RefPtr<dom::DOMQuad>> getBoxQuads(dom::Node&, const BoxQuadOptions&) { return {}; }

}  // namespace web::layout
