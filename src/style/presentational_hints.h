// Presentational hints (HTML §15.3 "presentational hints"; CSS Cascade 5 §6.2 treats them as author-level
// declarations with the lowest priority). Created by w0-style; later owned by style-cascade.
#pragma once

#include "base/ref_counted.h"
#include "css/om/property_value_set.h"
#include "dom/element.h"

namespace web::style {

// Collects `element.collectPresentationalHints` into a declaration block parsed in PresentationAttribute mode
// (null when the element has none).
RefPtr<css::CSSPropertyValueSet> collectPresentationalHints(const dom::Element&);

}  // namespace web::style
