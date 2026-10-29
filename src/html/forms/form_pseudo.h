// The form-related pseudo-class predicates (Selectors 4 §... and HTML §4.16.3): checked, indeterminate, default,
// disabled/enabled, valid/invalid, user-valid/user-invalid, in-range/out-of-range, required/optional, read-only/read-write,
// placeholder-shown, autofill. style's selector matching calls this for the states it does not read from Element
// virtuals. Owner: html-forms-dom.
#pragma once

#include "dom/element.h"

namespace web::html::forms {

bool matchesFormPseudo(const dom::Element& element, dom::PseudoState state);

}  // namespace web::html::forms
