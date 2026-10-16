#include "svg/filters/svg_filter.h"

namespace web::svg {

RefPtr<gfx::Bitmap> SVGFilterReference::apply(const gfx::Bitmap&, const gfx::Rect&, float) const { return nullptr; }

gfx::FilterOp makeReferenceFilterOp(RefPtr<SVGFilterElement> filter) {
  gfx::FilterOp op;
  op.kind = gfx::FilterOp::Kind::Reference;
  op.reference = std::make_shared<SVGFilterReference>(std::move(filter));
  return op;
}

}  // namespace web::svg
