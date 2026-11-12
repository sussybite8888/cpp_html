// Glue the layout manifest (src/layout/manifests/cssom_view.json) names: the CSSOM View members of Element,
// HTMLElement, Range and Document. They forward to layout/cssom_view.h, add the Promise<ScrollResult> of the scroll
// methods (settled with the scroll through browser's ScrollManager when the document has a page) and convert the IDL
// dictionaries (ScrollIntoViewOptions has a field layout's own struct does not name the same way).
#pragma once

#include <cstdint>
#include <variant>

#include "base/promise.h"
#include "base/ref_counted.h"
#include "browser/scroll/scroll_manager.h"
#include "dom/geometry/dom_rect.h"
#include "layout/layout_types.h"

namespace web::dom {
class Document;
class Element;
class Range;
}  // namespace web::dom

namespace web::bindings::layoutglue {

enum class ScrollLogicalPosition : uint8_t { Start, Center, End, Nearest };
enum class ScrollIntoViewContainer : uint8_t { All, Nearest };
struct ScrollIntoViewOptions {  // CSSOM View §6: ScrollOptions.behavior and the members of ScrollIntoViewOptions
  browser::ScrollBehavior behavior = browser::ScrollBehavior::Auto;
  ScrollLogicalPosition block = ScrollLogicalPosition::Start;
  ScrollLogicalPosition inlinePosition = ScrollLogicalPosition::Nearest;
  ScrollIntoViewContainer container = ScrollIntoViewContainer::All;
};

RefPtr<dom::DOMRectList> getClientRects(dom::Element&);
RefPtr<dom::DOMRect> getBoundingClientRect(dom::Element&);
RefPtr<dom::DOMRectList> getClientRects(dom::Range&);
RefPtr<dom::DOMRect> getBoundingClientRect(dom::Range&);
bool checkVisibility(dom::Element&, const layout::CheckVisibilityOptions&);

RefPtr<Promise> scrollIntoView(dom::Element&, const std::variant<bool, ScrollIntoViewOptions>&);
RefPtr<Promise> scroll(dom::Element&, const browser::ScrollToOptions&);
RefPtr<Promise> scroll(dom::Element&, double x, double y);
RefPtr<Promise> scrollTo(dom::Element&, const browser::ScrollToOptions&);
RefPtr<Promise> scrollTo(dom::Element&, double x, double y);
RefPtr<Promise> scrollBy(dom::Element&, const browser::ScrollToOptions&);
RefPtr<Promise> scrollBy(dom::Element&, double x, double y);

double scrollTop(dom::Element&);
void setScrollTop(dom::Element&, double);
double scrollLeft(dom::Element&);
void setScrollLeft(dom::Element&, double);
int32_t scrollWidth(dom::Element&);
int32_t scrollHeight(dom::Element&);
int32_t clientTop(dom::Element&);
int32_t clientLeft(dom::Element&);
int32_t clientWidth(dom::Element&);
int32_t clientHeight(dom::Element&);
double currentCSSZoom(dom::Element&);

dom::Element* offsetParent(dom::Element&);
int32_t offsetTop(dom::Element&);
int32_t offsetLeft(dom::Element&);
int32_t offsetWidth(dom::Element&);
int32_t offsetHeight(dom::Element&);

dom::Element* scrollingElement(dom::Document&);

}  // namespace web::bindings::layoutglue
