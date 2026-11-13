// SVG list parsing and serialisation, SVGTransformList::consolidate (SVG 2 §4.7, §8.4).
#include "svg/dom_types/svg_lists.h"

#include "svg/parsing/svg_parsing.h"

namespace web::svg {

// --- SVGLengthList ------------------------------------------------------------------------------------------------

void SVGLengthList::setFromString(const String& text) {
  std::vector<RefPtr<SVGLength>> items;
  std::vector<SVGLengthValue> values;
  if (parseLengthList(text.view(), values))  // an error leaves the list empty (SVG 2 §4.3.2)
    for (const SVGLengthValue& v : values) items.push_back(SVGLength::create(v, mode_));
  assignItems(std::move(items));
}

String SVGLengthList::toString() const {
  StringBuilder b;
  for (size_t i = 0; i < items_.size(); ++i) {
    if (i) b.append(u' ');
    b.append(serializeLength(items_[i]->specified()).view());
  }
  return b.releaseString();
}

RefPtr<SVGLengthList> SVGLengthList::parse(const String& text, SVGLengthMode mode) {
  RefPtr<SVGLengthList> list = create(mode);
  list->setFromString(text);
  return list;
}

// --- SVGNumberList ------------------------------------------------------------------------------------------------

void SVGNumberList::setFromString(const String& text) {
  std::vector<RefPtr<SVGNumber>> items;
  std::vector<double> values;
  if (parseNumberList(text.view(), values))
    for (double v : values) items.push_back(SVGNumber::create(v));
  assignItems(std::move(items));
}

String SVGNumberList::toString() const {
  std::vector<double> v;
  for (const auto& i : items_) v.push_back(i->value());
  return serializeNumberList(v);
}

RefPtr<SVGNumberList> SVGNumberList::parse(const String& text) {
  RefPtr<SVGNumberList> list = create();
  list->setFromString(text);
  return list;
}

// --- SVGPointList -------------------------------------------------------------------------------------------------

void SVGPointList::setFromString(const String& text) {
  std::vector<RefPtr<SVGPoint>> items;
  std::vector<gfx::DoublePoint> points;
  parsePoints(text.view(), points);  // points before a syntax error are kept (§9.8)
  for (const gfx::DoublePoint& p : points) items.push_back(SVGPoint::create(p.x, p.y));
  assignItems(std::move(items));
}

String SVGPointList::toString() const {
  std::vector<gfx::DoublePoint> p;
  for (const auto& i : items_) p.push_back({i->x(), i->y()});
  return serializePoints(p);
}

RefPtr<SVGPointList> SVGPointList::parse(const String& text) {
  RefPtr<SVGPointList> list = create();
  list->setFromString(text);
  return list;
}

// --- SVGStringList ------------------------------------------------------------------------------------------------

void SVGStringList::setFromString(const String& text) { assignItems(splitTokens(text.view(), comma_)); }

String SVGStringList::toString() const {
  StringBuilder b;
  for (size_t i = 0; i < items_.size(); ++i) {
    if (i) b.append(comma_ ? u',' : u' ');
    b.append(items_[i].view());
  }
  return b.releaseString();
}

// --- SVGTransformList ---------------------------------------------------------------------------------------------

void SVGTransformList::setFromString(const String& text) {
  std::vector<RefPtr<SVGTransform>> items;
  std::vector<ParsedTransform> parsed;
  if (parseTransformList(text.view(), parsed)) {  // an invalid list is an empty list (§8.5)
    for (const ParsedTransform& t : parsed) {
      RefPtr<SVGTransform> item = SVGTransform::create();
      switch (t.type) {
        case SVGTransformType::Translate: item->assignTranslate(t.matrix.e, t.matrix.f); break;
        case SVGTransformType::Scale: item->assignScale(t.matrix.a, t.matrix.d); break;
        case SVGTransformType::Rotate: item->assignRotate(t.angle, t.cx, t.cy); break;
        case SVGTransformType::SkewX: item->assignSkewX(t.angle); break;
        case SVGTransformType::SkewY: item->assignSkewY(t.angle); break;
        default: item->assignMatrix(t.matrix); break;
      }
      items.push_back(item);
    }
  }
  assignItems(std::move(items));
}

String SVGTransformList::toString() const {
  StringBuilder b;
  for (size_t i = 0; i < items_.size(); ++i) {
    if (i) b.append(u' ');
    b.append(items_[i]->valueAsString().view());
  }
  return b.releaseString();
}

RefPtr<SVGTransformList> SVGTransformList::parse(const String& text) {
  RefPtr<SVGTransformList> list = create();
  list->setFromString(text);
  return list;
}

RefPtr<SVGTransform> SVGTransformList::createSVGTransformFromMatrix(const dom::DOMMatrix2DInit& init, ExceptionState& es) const {
  RefPtr<SVGTransform> t = SVGTransform::create();
  t->setMatrix(init, es);
  return t;
}

gfx::AffineTransform SVGTransformList::totalMatrix() const {
  gfx::AffineTransform total;
  for (const RefPtr<SVGTransform>& t : items_) total = total * t->affine();
  return total;
}

// SVG 2 §8.4: "consolidate() ... replaces the list with a single matrix transform equal to the list's product".
RefPtr<SVGTransform> SVGTransformList::consolidate(ExceptionState& es) {
  if (!writable(es)) return nullptr;
  if (items_.empty()) return nullptr;
  RefPtr<SVGTransform> result = SVGTransform::create();
  result->assignMatrix(totalMatrix());
  release();
  items_.assign(1, result);
  adopt(items_[0]);
  changed();
  return result;
}

}  // namespace web::svg
