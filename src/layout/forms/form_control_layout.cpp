// Wave-0 stub of form control sizing (docs/design/layout.md §11 Forms): controls lay out their UA shadow trees as
// ordinary blocks. Created by w0-layout; replaced by layout-replaced-forms.
#include "layout/forms/metrics.h"

namespace web::layout {

std::optional<LogicalSize> formControlIntrinsicSize(const LayoutBox&) { return std::nullopt; }

}  // namespace web::layout
