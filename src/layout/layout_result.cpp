// LayoutResult (docs/design/layout.md §6). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/layout_result.h"

namespace web::layout {

RefPtr<const LayoutResult> LayoutResult::cloneWithSpace(const LayoutResult& other, const ConstraintSpace& space) {
  Init init = other.init_;
  init.space = space;
  if (init.bfcBlockOffset) {
    // Re-offset reuse: only the BFC block offset moved (no float or clearance dependency).
    init.bfcBlockOffset =
        *init.bfcBlockOffset - other.init_.space.bfcOffset().blockOffset + space.bfcOffset().blockOffset;
  }
  init.bfcLineOffset = space.bfcOffset().lineOffset;
  return create(std::move(init));
}

}  // namespace web::layout
