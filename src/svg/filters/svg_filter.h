// The gfx::BitmapFilter implementation for <filter> elements (docs/design/svg.md §5): CSS `filter: url(#id)`
// resolves to a FilterOp::Kind::Reference whose `reference` is an SVGFilterReference, so mixed chains such as
// `blur(2px) url(#f) sepia(1)` run in order. Owner after wave 0: svg-filters (the primitive graph and every fe*).
#pragma once

#include <memory>

#include "gfx/canvas_ext.h"
#include "svg/elements/svg_elements.h"

namespace web::svg {

class SVGFilterReference final : public gfx::BitmapFilter {
 public:
  explicit SVGFilterReference(RefPtr<SVGFilterElement> filter) : filter_(std::move(filter)) {}
  const SVGFilterElement* filterElement() const { return filter_.get(); }
  // Wave 0 leaves the source unchanged (the documented "null" result of BitmapFilter::apply).
  RefPtr<gfx::Bitmap> apply(const gfx::Bitmap& source, const gfx::Rect& referenceBoxDevice, float dsf) const override;

 private:
  RefPtr<SVGFilterElement> filter_;
};

// A FilterOp reference to `filter` for paint to place in a chain.
gfx::FilterOp makeReferenceFilterOp(RefPtr<SVGFilterElement> filter);

}  // namespace web::svg
