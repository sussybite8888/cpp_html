// CSSOM View geometry functions (CSSOM View §6-§7, docs/design/layout.md §13), mapped by bindings onto Element,
// HTMLElement, Range, Document and Window (src/layout/manifests/cssom_view.json, glue in
// src/bindings/custom/layout/), and the layout implementation of style::ResolvedValueProvider. Every function first
// brings style and layout up to date; elements without boxes return zero rects / 0. Rects come only from the geometry
// mapper (geometry/geometry_mapper.h). Created by w0-layout; owned by layout-cssom-view-json.
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "dom/geometry/dom_quad.h"
#include "dom/geometry/dom_rect.h"
#include "gfx/geometry.h"
#include "layout/layout_types.h"

namespace web::dom {
class Document;
class Element;
class Node;
class Range;
}  // namespace web::dom

namespace web::layout {

class ScrollableArea;

RefPtr<dom::DOMRect> getBoundingClientRect(dom::Element&);
RefPtr<dom::DOMRectList> getClientRects(dom::Element&);
RefPtr<dom::DOMRect> rangeGetBoundingClientRect(dom::Range&);
RefPtr<dom::DOMRectList> rangeGetClientRects(dom::Range&);
dom::Element* offsetParent(dom::Element&);
double offsetTop(dom::Element&);
double offsetLeft(dom::Element&);
double offsetWidth(dom::Element&);
double offsetHeight(dom::Element&);
double clientTop(dom::Element&);
double clientLeft(dom::Element&);
double clientWidth(dom::Element&);
double clientHeight(dom::Element&);
double scrollTop(dom::Element&);
void setScrollTop(dom::Element&, double);
double scrollLeft(dom::Element&);
void setScrollLeft(dom::Element&, double);
double scrollWidth(dom::Element&);
double scrollHeight(dom::Element&);
void scrollTo(dom::Element&, const ScrollToOptions&);
void scrollBy(dom::Element&, const ScrollToOptions&);
void scrollIntoView(dom::Element&, const ScrollIntoViewOptions&);
bool checkVisibility(dom::Element&, const CheckVisibilityOptions&);
std::vector<RefPtr<dom::DOMQuad>> getBoxQuads(dom::Node&, const BoxQuadOptions&);  // optional (Chrome does not ship it)

// CSSOM View §6 Document.scrollingElement: the root (standards mode), or body when it is not potentially scrollable
// (quirks mode); null otherwise.
dom::Element* scrollingElement(dom::Document&);
// Element.currentCSSZoom (CSS Viewport 1 §3): the cumulative effective zoom of the element, 1 without a box.
double currentCSSZoom(dom::Element&);

// CSSOM View §6.4: the scroll box the scroll* members of `element` act on: the viewport for the scrolling element,
// the element's own scrollable area when it is a scroll container, null otherwise.
ScrollableArea* scrollingAreaFor(dom::Element&);

// CSSOM View §6.6 "scroll an element into view": the scroll offsets that bring `element` into view, innermost scroll
// container first, each computed after the scrolls before it have moved the element. Applying the steps (instantly here,
// with animation and scroll events by browser's ScrollManager) is the caller's choice.
struct ScrollIntoViewStep {
  ScrollableArea* area = nullptr;
  gfx::Point offset;
};
std::vector<ScrollIntoViewStep> planScrollIntoView(dom::Element&, const ScrollIntoViewOptions&);

// Installs layout's style::ResolvedValueProvider (once per process; LayoutView's constructor calls it).
void installResolvedValueProvider();

}  // namespace web::layout
