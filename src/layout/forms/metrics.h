// Chrome macOS form-control metrics (ARCHITECTURE.md §15 "Form controls", docs/design/layout.md §11 Forms), measured
// from Chrome on tests/pages/forms by layout-replaced-forms, which owns this file.
#pragma once

#include <optional>

#include "layout/geometry/logical.h"

namespace web::layout {

class LayoutBox;

// Intrinsic content size of a form control (text fields: size x avgCharWidth + maxCharWidth - avgCharWidth; buttons,
// checkbox/radio 13x13, select, range, ...); nullopt when the box is not a form control.
std::optional<LogicalSize> formControlIntrinsicSize(const LayoutBox&);

}  // namespace web::layout
