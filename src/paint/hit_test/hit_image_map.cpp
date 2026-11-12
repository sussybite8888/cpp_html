// Image maps (HTML §4.8.14): an <img> or <object> whose usemap names a <map> is hit through the <area> under the point; the
// area, not the image, is the element the point is over (Blink: HTMLMapElement::AreaForPoint through LayoutImage).
#include "dom/element.h"
#include "html/elements/embedded/html_map_area.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "paint/hit_test/hit_walk.h"

namespace web::paint {

dom::Element* imageMapAreaAt(const layout::LayoutObject& image, const layout::PhysicalBoxFragment& fragment, gfx::DoublePoint p) {
  if (!image.node() || !image.node()->isElementNode()) return nullptr;
  html::HTMLMapElement* map = html::imageMapFor(static_cast<const dom::Element&>(*image.node()));
  if (!map) return nullptr;
  // The coordinates are those of the image's content box (HTML §4.8.14.1: percentages resolve against its size).
  const layout::PhysicalRect content = fragment.contentBoxRect();
  const double x = p.x - content.x().toDouble(), y = p.y - content.y().toDouble();
  const double width = content.width().toDouble(), height = content.height().toDouble();
  // Tree order; a `default` area only when no shape contains the point.
  html::HTMLAreaElement* fallback = nullptr;
  for (dom::Node* n = map->firstChild(); n;) {
    if (auto* area = dynamic_cast<html::HTMLAreaElement*>(n)) {
      if (area->shape() == html::HTMLAreaElement::Shape::Default) {
        if (!fallback) fallback = area;
      } else if (area->containsPoint(x, y, width, height)) {
        return area;
      }
    }
    if (n->firstChild()) {
      n = n->firstChild();
    } else {
      while (n && n != map && !n->nextSibling()) n = n->parentNode();
      if (!n || n == map) break;
      n = n->nextSibling();
    }
  }
  return fallback;
}

}  // namespace web::paint
