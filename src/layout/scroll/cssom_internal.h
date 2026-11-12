// Helpers shared by the files of layout-cssom-view-json (cssom_view.cpp, scroll/scroll_into_view.cpp,
// scroll/resolved_values.cpp). Not a public header.
#pragma once

#include <optional>

#include "dom/element.h"
#include "layout/geometry/physical.h"
#include "layout/layout_object.h"

namespace web::layout::cssom {

// Brings style and layout up to date; null for a disconnected element or one without a box.
LayoutObject* updatedLayoutObject(dom::Element&);
const LayoutBox* asBox(const LayoutObject*);
bool isHTMLTag(const dom::Element&, const char* localName);
bool isPotentiallyScrollable(const dom::Element&);  // CSSOM View §6: has a box and scrolls its own overflow
// Border-box rect in root coordinates (untransformed, unscrolled) of the object's first fragment / first line piece, and
// of the union of its pieces.
std::optional<PhysicalRect> firstBorderBoxInRoot(const LayoutObject&);
std::optional<PhysicalRect> allBorderBoxesInRoot(const LayoutObject&);

}  // namespace web::layout::cssom
