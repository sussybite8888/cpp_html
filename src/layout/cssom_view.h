// CSSOM View geometry functions (CSSOM View §6-§7, docs/design/layout.md §13), mapped by bindings onto Element,
// HTMLElement, Range, Document and Window, and the layout implementation of style::ResolvedValueProvider. Every
// function first brings style and layout up to date; elements without boxes return zero rects / 0. Rects come only
// from the geometry mapper. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "dom/geometry/dom_quad.h"
#include "dom/geometry/dom_rect.h"
#include "layout/layout_types.h"

namespace web::dom {
class Element;
class Node;
class Range;
}  // namespace web::dom

namespace web::layout {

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
std::vector<RefPtr<dom::DOMQuad>> getBoxQuads(dom::Node&, const BoxQuadOptions&);  // optional

// Installs layout's style::ResolvedValueProvider (once per process; LayoutView's constructor calls it).
void installResolvedValueProvider();

}  // namespace web::layout
