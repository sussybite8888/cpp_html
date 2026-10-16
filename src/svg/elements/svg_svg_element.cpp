// SVGSVGElement members that need parsing or value construction (SVG 2 §5.2).
#include "svg/elements/svg_svg_element.h"

#include "svg/parsing/svg_parsing.h"

namespace web::svg {

RefPtr<SVGAnimatedRect> SVGSVGElement::viewBox() const {
  gfx::DoubleRect box;
  if (!parseViewBox(getAttribute(AtomicString("viewBox")).view(), box)) box = {};
  return SVGAnimatedRect::create(SVGRect::create(box.x, box.y, box.width, box.height));
}

RefPtr<SVGAnimatedPreserveAspectRatio> SVGSVGElement::preserveAspectRatio() const {
  SVGPreserveAspectRatioValue v;
  if (!parsePreserveAspectRatio(getAttribute(AtomicString("preserveAspectRatio")).view(), v)) v = {};
  return SVGAnimatedPreserveAspectRatio::create(SVGPreserveAspectRatio::create(v));
}

RefPtr<SVGMatrix> SVGSVGElement::createSVGMatrix() const { return SVGMatrix::fromData(dom::MatrixData()); }

RefPtr<SVGTransform> SVGSVGElement::createSVGTransformFromMatrix(const dom::DOMMatrix2DInit& init, ExceptionState& es) const {
  RefPtr<SVGTransform> t = SVGTransform::create();
  t->setMatrix(init, es);
  return t;
}

}  // namespace web::svg
