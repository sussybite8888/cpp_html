// ForeignPainter registry (docs/design/paint.md §8). Main thread only.
#include "paint/foreign_paint.h"

#include <unordered_map>

#include "dom/element.h"
#include "layout/layout_object.h"

namespace web::paint {

namespace {

std::unordered_map<AtomicString, ForeignPainter*>& registry() {
  static std::unordered_map<AtomicString, ForeignPainter*> map;
  return map;
}

}  // namespace

void registerForeignPainter(const AtomicString& namespaceURI, ForeignPainter* painter) {
  if (painter) registry()[namespaceURI] = painter;
  else registry().erase(namespaceURI);
}

ForeignPainter* foreignPainterFor(const AtomicString& namespaceURI) {
  auto& map = registry();
  if (map.empty()) return nullptr;
  auto it = map.find(namespaceURI);
  return it == map.end() ? nullptr : it->second;
}

const AtomicString& svgNamespace() {
  static const AtomicString ns("http://www.w3.org/2000/svg");
  return ns;
}

ForeignPainter* foreignPainterFor(const layout::LayoutObject& object) {
  if (registry().empty()) return nullptr;
  dom::Node* node = object.node();
  if (!node || !node->isElementNode()) return nullptr;
  return foreignPainterFor(static_cast<dom::Element*>(node)->namespaceURI());
}

}  // namespace web::paint
