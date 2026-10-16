// SVG list parsing helpers and SVGTransformList::consolidate (SVG 2 §4.7, §8.4).
#include "svg/dom_types/svg_lists.h"

#include "svg/parsing/svg_parsing.h"

namespace web::svg {

RefPtr<SVGLengthList> SVGLengthList::parse(const String& text) {
  RefPtr<SVGLengthList> list = create();
  std::vector<SVGLengthValue> values;
  if (parseLengthList(text.view(), values))
    for (const SVGLengthValue& v : values) list->appendItem(SVGLength::create(v));
  return list;
}

RefPtr<SVGNumberList> SVGNumberList::parse(const String& text) {
  RefPtr<SVGNumberList> list = create();
  std::vector<double> values;
  if (parseNumberList(text.view(), values))
    for (double v : values) list->appendItem(SVGNumber::create(v));
  return list;
}

RefPtr<SVGPointList> SVGPointList::parse(const String& text) {
  RefPtr<SVGPointList> list = create();
  std::vector<gfx::DoublePoint> points;
  parsePoints(text.view(), points);  // points before a syntax error are kept (§9.8)
  for (const gfx::DoublePoint& p : points) list->appendItem(SVGPoint::create(p.x, p.y));
  return list;
}

RefPtr<SVGTransformList> SVGTransformList::parse(const String& text) {
  RefPtr<SVGTransformList> list = create();
  std::vector<ParsedTransform> parsed;
  if (!parseTransformList(text.view(), parsed)) return list;  // an invalid list is an empty list (§8.5)
  for (const ParsedTransform& t : parsed) {
    RefPtr<SVGTransform> item = SVGTransform::create();
    ExceptionState ignored;
    item->setMatrix({t.matrix.a, t.matrix.b, t.matrix.c, t.matrix.d, t.matrix.e, t.matrix.f}, ignored);
    list->appendItem(item);
  }
  return list;
}

gfx::AffineTransform SVGTransformList::totalMatrix() const {
  gfx::AffineTransform total;
  for (const RefPtr<SVGTransform>& t : items_) total = total * t->affine();
  return total;
}

RefPtr<SVGTransform> SVGTransformList::consolidate() {
  if (items_.empty()) return nullptr;
  RefPtr<SVGTransform> result = SVGTransform::create();
  gfx::AffineTransform m = totalMatrix();
  ExceptionState ignored;
  result->setMatrix({m.a, m.b, m.c, m.d, m.e, m.f}, ignored);
  items_.assign(1, result);
  return result;
}

}  // namespace web::svg
