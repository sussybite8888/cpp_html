// CSSOM View geometry (CSSOM View §6-§7) and Range rects (§6.5). Every number comes from the geometry mapper or from
// the first fragments of the boxes, with Chrome's rounding: offset*/client* are integers (Blink's SnapSizeToPixel of the
// size at its location), scroll* sizes are snapped, scroll offsets are whole pixels. The resolved values of CSSOM §9
// live in resolved_values.cpp, scrolling into view in scroll/scroll_into_view.cpp.
#include "layout/cssom_view.h"

#include <algorithm>
#include <cmath>
#include <unordered_set>

#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "layout/scroll/cssom_internal.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed_style.h"

namespace web::layout {

using namespace cssom;

namespace cssom {

LayoutObject* updatedLayoutObject(dom::Element& e) {
  e.document().updateStyleAndLayoutIfNeeded();
  return e.isConnected() ? e.layoutObject() : nullptr;
}

const LayoutBox* asBox(const LayoutObject* o) { return o && o->isBox() ? static_cast<const LayoutBox*>(o) : nullptr; }

bool isHTMLTag(const dom::Element& e, const char* name) {
  return e.isHTMLElement() && e.localName() == AtomicString(name);
}

// CSSOM View §6: an element is potentially scrollable when it has a box, is not the body (or the root's overflow
// leaves the body its own), and scrolls overflow itself. Blink's IsPotentiallyScrollable.
bool isPotentiallyScrollable(const dom::Element& e) {
  const LayoutBox* box = asBox(e.layoutObject());
  return box && !box->isView() && box->isScrollContainer();
}

// Border-box rect of the object's first fragment in root coordinates, untransformed and unscrolled; for an inline
// object the first line piece (Blink's FirstLineBoxTopLeft).
std::optional<PhysicalRect> firstBorderBoxInRoot(const LayoutObject& o) {
  if (const LayoutBox* box = asBox(&o)) {
    const PhysicalBoxFragment* f = box->firstFragment();
    if (!f) return std::nullopt;
    return PhysicalRect{box->isView() ? PhysicalOffset{} : fragmentOffsetInRoot(*box, 0), f->size()};
  }
  std::span<const InlineFragmentRef> refs = o.isInline() ? static_cast<const LayoutInline&>(o).fragmentRefs()
                                                         : std::span<const InlineFragmentRef>();
  for (const InlineFragmentRef& ref : refs) {
    PhysicalRect r;
    if (!resolveInlineFragmentRef(ref, &r)) continue;
    return r.moved(fragmentOffsetInRoot(*ref.containingBox, ref.fragmentIndex));
  }
  return std::nullopt;
}

// The union of every line piece of an inline object (Blink's LinesBoundingBox), or its box.
std::optional<PhysicalRect> allBorderBoxesInRoot(const LayoutObject& o) {
  if (!o.isInline()) return firstBorderBoxInRoot(o);
  std::optional<PhysicalRect> united;
  for (const InlineFragmentRef& ref : static_cast<const LayoutInline&>(o).fragmentRefs()) {
    PhysicalRect r;
    if (!resolveInlineFragmentRef(ref, &r)) continue;
    r = r.moved(fragmentOffsetInRoot(*ref.containingBox, ref.fragmentIndex));
    if (united) united->uniteEvenIfEmpty(r); else united = r;
  }
  return united;
}

}  // namespace cssom

namespace {

// Chrome's SnapSizeToPixel of a size at the pixel grid origin: round half up, so 0.3 px is 0 and 115.6875 px is 116. (A
// size is snapped against its own position only when it is painted; the CSSOM View integers are not.)
int snapSize(LayoutUnit size) { return size.round(); }

bool scrollsViewport(dom::Element& e) { return scrollingElement(e.document()) == &e; }

RefPtr<dom::DOMRect> toDOMRect(const gfx::DoubleRect& r) { return dom::DOMRect::create(r.x, r.y, r.width, r.height); }

// gfx::RectF::Union as Blink's Element::getBoundingClientRect uses it: an empty rect (no width or no height) is
// replaced by the next one and never extends a non-empty one, so only when every rect is empty does the last stay.
RefPtr<dom::DOMRect> boundingRectOf(const std::vector<gfx::DoubleQuad>& quads) {
  if (quads.empty()) return dom::DOMRect::create();
  gfx::DoubleRect result;
  for (const gfx::DoubleQuad& q : quads) {
    gfx::DoubleRect r = q.boundingBox();
    if (result.isEmpty()) result = r;
    else if (!r.isEmpty()) result = result.uniteEvenIfEmpty(r);
  }
  return toDOMRect(result);
}

RefPtr<dom::DOMRectList> rectListOf(const std::vector<gfx::DoubleQuad>& quads) {
  std::vector<RefPtr<dom::DOMRect>> rects;
  for (const gfx::DoubleQuad& q : quads) rects.push_back(toDOMRect(q.boundingBox()));
  return dom::DOMRectList::create(std::move(rects));
}

// --- Range rects (CSSOM View §6.5, Blink's Range::GetBorderAndTextQuads) ---------------------------------------------

// Whether `node`, met between the first and the last node of the range, lies wholly inside it (DOM §5.5 "contained"):
// everything in that stretch of the tree is except the ancestors of the boundary containers, which only hold a boundary
// point. O(depth), so a range over many siblings stays linear.
bool containedInRange(const dom::Range& range, const dom::Node& node) {
  return !node.contains(range.startContainer()) && !node.contains(range.endContainer());
}

dom::Node* childAtOffset(dom::Node& n, unsigned offset) {
  return n.isContainerNode() ? dom::NodeTraversal::childAt(static_cast<dom::ContainerNode&>(n), offset) : nullptr;
}

void appendTextQuads(const dom::Text& text, uint32_t start, uint32_t end, std::vector<gfx::DoubleQuad>& out) {
  const LayoutObject* lo = text.layoutObject();
  if (!lo || !lo->isText()) return;
  const auto& lt = static_cast<const LayoutText&>(*lo);
  for (const gfx::DoubleQuad& q : textQuads(lt, start, end, kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll))
    out.push_back(q);
  // ::first-letter: the letters live in a second LayoutText of the same node, below the first-letter box.
  if (const LayoutObject* part = lt.firstLetterPart()) {
    for (const LayoutObject* d = part->isText() ? part : part->firstChild(); d; d = d->nextInPreOrder(part))
      if (d->isText())
        for (const gfx::DoubleQuad& q : textQuads(static_cast<const LayoutText&>(*d), start, end,
                                                  kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll))
          out.push_back(q);
  }
}

std::vector<gfx::DoubleQuad> rangeQuads(dom::Range& range) {
  std::vector<gfx::DoubleQuad> quads;
  dom::Node* startContainer = range.startContainer();
  dom::Node* endContainer = range.endContainer();
  if (!startContainer || !endContainer) return quads;
  range.startContainer()->document().updateStyleAndLayoutIfNeeded();
  // The nodes the range touches, in tree order: from the first node after the start boundary point to the last one
  // before the end boundary point (a Text container counts when partially selected).
  dom::Node* first = startContainer->isCharacterDataNode() ? startContainer
                     : childAtOffset(*startContainer, range.startOffset())
                         ? childAtOffset(*startContainer, range.startOffset())
                         : dom::NodeTraversal::nextSkippingChildren(*startContainer);
  dom::Node* stop = endContainer->isCharacterDataNode() ? dom::NodeTraversal::nextSkippingChildren(*endContainer)
                    : childAtOffset(*endContainer, range.endOffset())
                        ? childAtOffset(*endContainer, range.endOffset())
                        : dom::NodeTraversal::nextSkippingChildren(*endContainer);
  for (dom::Node* node = first; node && node != stop; node = dom::NodeTraversal::next(*node)) {
    if (node->isElementNode()) {
      // §6.5: "for each element selected by the range, whose parent is not selected by the range": the element itself
      // (not its ancestors that merely hold a boundary point) with its border boxes.
      if (!containedInRange(range, *node)) continue;
      if (dom::Node* p = node->parentNode(); p && p != startContainer && p != endContainer && containedInRange(range, *p))
        continue;
      auto* element = static_cast<dom::Element*>(node);
      if (LayoutObject* o = element->layoutObject())
        for (const gfx::DoubleQuad& q : mapLocalQuadsToViewport(*o)) quads.push_back(q);
    } else if (node->isTextNode()) {
      const auto* text = static_cast<const dom::Text*>(node);
      const uint32_t start = node == startContainer ? range.startOffset() : 0;
      const uint32_t end = node == endContainer ? range.endOffset() : text->length();
      appendTextQuads(*text, start, end, quads);
    }
  }
  return quads;
}

}  // namespace

// CSSOM View §6.4 getBoundingClientRect / getClientRects.
RefPtr<dom::DOMRect> getBoundingClientRect(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  return o ? boundingRectOf(mapLocalQuadsToViewport(*o)) : dom::DOMRect::create();
}

RefPtr<dom::DOMRectList> getClientRects(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  return rectListOf(o ? mapLocalQuadsToViewport(*o) : std::vector<gfx::DoubleQuad>());
}

RefPtr<dom::DOMRect> rangeGetBoundingClientRect(dom::Range& range) { return boundingRectOf(rangeQuads(range)); }
RefPtr<dom::DOMRectList> rangeGetClientRects(dom::Range& range) { return rectListOf(rangeQuads(range)); }

// CSSOM View §7 offsetParent (Blink's LayoutObject::OffsetParent): the nearest ancestor box that is positioned (or
// contains absolute descendants), the body, or for a non-positioned element a table, th or td.
dom::Element* offsetParent(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o || o->isDocumentElement() || isHTMLTag(e, "body") || o->isFixedPositioned()) return nullptr;
  const bool positioned = o->style().position() != style::EPosition::Static;
  for (const LayoutObject* a = o->parent(); a; a = a->parent()) {
    auto* node = a->node();
    if (!node || !node->isElementNode() || a->isPseudoElement()) continue;
    auto* ae = static_cast<dom::Element*>(node);
    if (a->canContainAbsolutePositionObjects() || isHTMLTag(*ae, "body") ||
        (!positioned && (isHTMLTag(*ae, "td") || isHTMLTag(*ae, "th") || isHTMLTag(*ae, "table"))))
      return ae;
  }
  return nullptr;
}

namespace {

// Position of the element's border-box top-left from its offsetParent's padding edge (from the initial containing block
// when there is none, or it is a static body): Blink's AdjustedPositionRelativeTo. Transforms and scrolling do not count.
std::optional<PhysicalOffset> offsetFromParent(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o) return std::nullopt;
  std::optional<PhysicalRect> r = firstBorderBoxInRoot(*o);
  if (!r) return std::nullopt;
  PhysicalOffset off = r->offset;
  dom::Element* parent = offsetParent(e);
  const LayoutBox* pb = parent ? asBox(parent->layoutObject()) : nullptr;
  if (pb && !(isHTMLTag(*parent, "body") && !pb->isPositioned())) {
    if (std::optional<PhysicalRect> pr = firstBorderBoxInRoot(*pb)) off -= pr->offset;
    PhysicalBoxStrut b = pb->borderWidths();
    off -= PhysicalOffset{b.left, b.top};
  }
  return off;
}

}  // namespace

double offsetTop(dom::Element& e) {
  std::optional<PhysicalOffset> off = offsetFromParent(e);
  return off && !isHTMLTag(e, "body") ? off->top.round() : 0;
}
double offsetLeft(dom::Element& e) {
  std::optional<PhysicalOffset> off = offsetFromParent(e);
  return off && !isHTMLTag(e, "body") ? off->left.round() : 0;
}

// The sizes Chrome reports for offset*, client* and scroll* are the layout sizes rounded to whole pixels on their own
// (measured: a 115.6875 px border box is 116 wherever it sits, which snapping against its fractional position would
// make 115), so every one goes through snapSizeToPixel with the grid origin as location.
double offsetWidth(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  std::optional<PhysicalRect> r = o ? allBorderBoxesInRoot(*o) : std::nullopt;
  return r ? snapSize(r->width()) : 0;
}
double offsetHeight(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  std::optional<PhysicalRect> r = o ? allBorderBoxesInRoot(*o) : std::nullopt;
  return r ? snapSize(r->height()) : 0;
}

// CSSOM View §7 client*: the border widths, and the padding box (the viewport for the scrolling element). Boxes only:
// an inline box reports 0 (Blink's Element::GetLayoutBox).
namespace {
const PhysicalBoxFragment* blockFragment(dom::Element& e) {
  const LayoutBox* box = asBox(updatedLayoutObject(e));
  return box ? box->firstFragment() : nullptr;
}
// Blink's Element::clientWidth special case: the root element (standards mode) or the body (quirks mode) reports the
// viewport, whether or not the body is the scrolling element.
bool isViewportBox(dom::Element& e) {
  const dom::Document& d = e.document();
  return blockFragment(e) && (d.inQuirksMode() ? &e == d.body() : &e == d.documentElement());
}
}  // namespace

namespace {
// The border box of the root of a foreign (SVG, MathML) subtree, which has no CSS fragment: its first quad from the
// ForeignGeometryProvider through the mapper. Only the root is a box for client*/scroll* (Blink's LayoutSVGRoot).
std::optional<gfx::DoubleRect> foreignRootBox(dom::Element& e) {
  const LayoutObject* o = e.layoutObject();
  if (!o || !o->isForeign() || (o->parent() && o->parent()->isForeign())) return std::nullopt;
  std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*o);
  if (quads.empty()) return std::nullopt;
  return quads.front().boundingBox();
}
}  // namespace

double clientTop(dom::Element& e) {
  const PhysicalBoxFragment* f = blockFragment(e);
  return f ? snapSize(f->borders().top) : 0;
}
double clientLeft(dom::Element& e) {
  const PhysicalBoxFragment* f = blockFragment(e);
  return f ? snapSize(f->borders().left) : 0;
}
double clientWidth(dom::Element& e) {
  const PhysicalBoxFragment* f = blockFragment(e);
  if (!f) {
    std::optional<gfx::DoubleRect> r = foreignRootBox(e);
    return r ? std::lround(r->width) : 0;
  }
  if (isViewportBox(e)) return e.layoutObject()->view().viewportSize().width.toInt();
  return snapSize(f->paddingBoxRect().width());
}
double clientHeight(dom::Element& e) {
  const PhysicalBoxFragment* f = blockFragment(e);
  if (!f) {
    std::optional<gfx::DoubleRect> r = foreignRootBox(e);
    return r ? std::lround(r->height) : 0;
  }
  if (isViewportBox(e)) return e.layoutObject()->view().viewportSize().height.toInt();
  return snapSize(f->paddingBoxRect().height());
}

// CSSOM View §6.2: the root element in standards mode, the body in quirks mode unless the body scrolls itself.
dom::Element* scrollingElement(dom::Document& d) {
  d.updateStyleAndLayoutIfNeeded();
  dom::Element* root = d.documentElement();
  if (!root) return nullptr;
  if (!d.inQuirksMode()) return root;
  dom::Element* body = d.body();
  return body && !isPotentiallyScrollable(*body) ? body : nullptr;
}

double currentCSSZoom(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  return o ? o->style().effectiveZoom() : 1;
}

// CSSOM View §6.4: the scrolling box the scroll* APIs of the element act on.
ScrollableArea* scrollingAreaFor(dom::Element& e) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o) return nullptr;
  if (scrollsViewport(e)) return &o->view().viewportScroller();
  const LayoutBox* box = asBox(o);
  return box && !box->isView() && box->isScrollContainer() ? box->scrollableArea() : nullptr;
}

double scrollTop(dom::Element& e) {
  ScrollableArea* a = scrollingAreaFor(e);
  return a ? a->scrollOffset().y : 0;
}
double scrollLeft(dom::Element& e) {
  ScrollableArea* a = scrollingAreaFor(e);
  return a ? a->scrollOffset().x : 0;
}
void setScrollTop(dom::Element& e, double v) { scrollTo(e, {std::nullopt, v}); }
void setScrollLeft(dom::Element& e, double v) { scrollTo(e, {v, std::nullopt}); }

// scrollWidth/scrollHeight (CSSOM View §6.4; Blink's LayoutBox::ScrollWidth): a scroll container reports the size of its
// scrollable overflow area (both directions: with overflow to the left or top the width is not the right edge); a box
// with visible overflow reports how far its overflow reaches from the padding edge, at least its padding box.
namespace {
int scrollExtent(dom::Element& e, bool horizontal) {
  LayoutObject* o = updatedLayoutObject(e);
  const LayoutBox* box = asBox(o);
  if (!box) {
    std::optional<gfx::DoubleRect> r = foreignRootBox(e);
    return r ? static_cast<int>(std::lround(horizontal ? r->width : r->height)) : 0;
  }
  const PhysicalBoxFragment* f = box->firstFragment();
  if (!f) return 0;
  if (scrollsViewport(e)) {
    const PhysicalRect doc = o->view().documentRectPhysical();
    return snapSize(horizontal ? doc.width() : doc.height());
  }
  const PhysicalRect padding = f->paddingBoxRect();
  PhysicalRect overflow = f->scrollableOverflow();
  overflow.uniteEvenIfEmpty(padding);
  overflow = overflow.moved(-padding.offset);  // relative to the padding edge
  if (box->scrollableArea()) {
    const PhysicalRect r = box->scrollableArea()->scrollableOverflowRect();
    return snapSize(horizontal ? r.width() : r.height());
  }
  if (horizontal) {
    const LayoutUnit client = padding.width();
    const LayoutUnit extent = o->style().writingDirection().isLtr() ? gfx::layoutMax(client, overflow.right())
                                                                    : client - gfx::layoutMin(LayoutUnit(), overflow.x());
    return snapSize(extent);
  }
  return snapSize(gfx::layoutMax(padding.height(), overflow.bottom()));
}
}  // namespace

double scrollWidth(dom::Element& e) { return scrollExtent(e, true); }
double scrollHeight(dom::Element& e) { return scrollExtent(e, false); }

// CSSOM View §6.4 scroll(): non-finite coordinates are 0, a missing one keeps the current offset.
void scrollTo(dom::Element& e, const ScrollToOptions& o) {
  ScrollableArea* a = scrollingAreaFor(e);
  if (!a) return;
  auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
  gfx::Point p = a->scrollOffset();
  if (o.left) p.x = static_cast<float>(finite(*o.left));
  if (o.top) p.y = static_cast<float>(finite(*o.top));
  a->setScrollOffset(p, ScrollType::Programmatic);
}

void scrollBy(dom::Element& e, const ScrollToOptions& o) {
  ScrollableArea* a = scrollingAreaFor(e);
  if (!a) return;
  auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
  ScrollToOptions abs = o;
  abs.left = a->scrollOffset().x + (o.left ? finite(*o.left) : 0);
  abs.top = a->scrollOffset().y + (o.top ? finite(*o.top) : 0);
  scrollTo(e, abs);
}

// CSSOM View §6.1 checkVisibility(), with Chrome's rules: no box, display:contents and a skipped content-visibility
// subtree are not visible; opacity and visibility only when asked.
bool checkVisibility(dom::Element& e, const CheckVisibilityOptions& options) {
  LayoutObject* o = updatedLayoutObject(e);
  if (!o) return false;
  if (options.checkVisibilityCSS || options.visibilityProperty) {
    if (o->style().visibility() != style::EVisibility::Visible) return false;
  }
  for (const LayoutObject* a = o; a && !a->isView(); a = a->parent()) {
    if ((options.checkOpacity || options.opacityProperty) && a->style().opacity() == 0) return false;
    // Elements below a content-visibility:hidden element are skipped; an `auto` one only counts when asked.
    if (a != o && a->isBox()) {
      const auto cv = a->style().contentVisibility();
      if (cv == style::EContentVisibility::Hidden) return false;
      if (cv == style::EContentVisibility::Auto && options.contentVisibilityAuto && !a->isDocumentElement()) {
        const LayoutBox* box = asBox(a);
        if (box && !box->firstFragment()) return false;
      }
    }
  }
  return true;
}

// Geometry Interfaces / CSSOM View §9 getBoxQuads (Chrome does not ship it, the layout tests use it): the quads of the
// margin, border, padding or content box of every fragment of the node, relative to the viewport or to `relativeTo`.
std::vector<RefPtr<dom::DOMQuad>> getBoxQuads(dom::Node& node, const BoxQuadOptions& options) {
  std::vector<RefPtr<dom::DOMQuad>> out;
  node.document().updateStyleAndLayoutIfNeeded();
  const LayoutObject* o = node.layoutObject();
  if (!o || !node.isConnected()) return out;
  auto toQuad = [](const gfx::DoubleQuad& q) {
    auto pt = [](gfx::DoublePoint p) { return dom::DOMPointInit{p.x, p.y, 0, 1}; };
    return dom::DOMQuad::create(pt(q.p1), pt(q.p2), pt(q.p3), pt(q.p4));
  };
  gfx::DoublePoint origin;  // viewport position of `relativeTo`'s border box
  if (options.relativeTo) {
    const LayoutObject* r = options.relativeTo->layoutObject();
    if (!r) return out;
    std::vector<gfx::DoubleQuad> rq = mapLocalQuadsToViewport(*r);
    if (rq.empty()) return out;
    origin = rq.front().p1;
  }
  auto place = [&](gfx::DoubleQuad q) {
    for (gfx::DoublePoint* p : {&q.p1, &q.p2, &q.p3, &q.p4}) {
      p->x -= origin.x;
      p->y -= origin.y;
    }
    return q;
  };
  if (o->isText()) {
    for (const gfx::DoubleQuad& q : mapLocalQuadsToViewport(*o)) out.push_back(toQuad(place(q)));
    return out;
  }
  const LayoutBox* box = asBox(o);
  const PhysicalBoxFragment* f = box ? box->firstFragment() : nullptr;
  if (!box || !f) {
    for (const gfx::DoubleQuad& q : mapLocalQuadsToViewport(*o)) out.push_back(toQuad(place(q)));
    return out;
  }
  for (size_t i = 0; box->fragment(i); ++i) {
    const PhysicalBoxFragment* frag = box->fragment(i);
    PhysicalRect local = frag->borderBoxRect();
    switch (options.box) {
      case BoxQuadOptions::Box::Margin: {
        const LayoutBox* cb = box->containingBlock();
        const PhysicalBoxFragment* cf = cb ? cb->firstFragment() : nullptr;
        const LayoutUnit base = cf ? cf->contentBoxRect().width() : LayoutUnit();
        PhysicalBoxStrut m = computePhysicalMargins(box->style(), base);
        local = {{-m.left, -m.top}, {local.width() + m.horizontalSum(), local.height() + m.verticalSum()}};
        break;
      }
      case BoxQuadOptions::Box::Border: break;
      case BoxQuadOptions::Box::Padding: local = frag->paddingBoxRect(); break;
      case BoxQuadOptions::Box::Content: local = frag->contentBoxRect(); break;
    }
    out.push_back(toQuad(place(mapLocalRectToAncestor(*box, local, nullptr, kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll))));
  }
  return out;
}

}  // namespace web::layout
