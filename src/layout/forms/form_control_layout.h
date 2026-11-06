// Entry points of form control layout (docs/design/layout.md §11 Forms). A control's box reports
// FormattingContextKind::Fieldset (shared with <fieldset>): layoutFieldset / computeMinMaxSizesFieldset hand the
// controls to these. Owned by layout-replaced-forms.
#pragma once

#include "layout/layout_algorithm.h"

namespace web::dom {
class Element;
}

namespace web::layout {

// Whether forms/ lays out the element's box itself: <input> (not hidden or image), <textarea>, <select>, <button>.
bool formControlHasOwnLayout(const dom::Element&);

RefPtr<const LayoutResult> layoutFormControl(const BlockNode&, const ConstraintSpace&, const BlockBreakToken*);
MinMaxSizesResult computeMinMaxSizesFormControl(const BlockNode&, const ConstraintSpace&, MinMaxSizesType);

}  // namespace web::layout
