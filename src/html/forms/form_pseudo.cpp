#include "dom/character_data.h"
#include "html/forms/form_pseudo.h"

#include "html/elements/forms/form_associated_custom.h"
#include "html/elements/forms/html_controls.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "html/elements/forms/html_textarea_element.h"
#include "html/forms/form_support.h"

namespace web::html::forms {

namespace {
template <class T>
const T* as(const dom::Element& e, const AtomicString& tag) {
  return isHTMLTag(&e, tag) ? static_cast<const T*>(static_cast<const HTMLElement*>(&e)) : nullptr;
}
}  // namespace

// HTML §4.16.3 "Pseudo-classes": :checked, :indeterminate, :default, :disabled/:enabled, :valid/:invalid,
// :user-valid/:user-invalid, :in-range/:out-of-range, :required/:optional, :read-only/:read-write and
// :placeholder-shown, each matched against the element's form-control state (the list follows the spec's order).
bool matchesFormPseudo(const dom::Element& e, dom::PseudoState state) {
  using PS = dom::PseudoState;
  if (!e.isHTMLElement()) return false;
  auto& element = const_cast<dom::Element&>(e);
  ListedElement* listed = listedElementOf(element);
  switch (state) {
    case PS::Checked:
      if (auto* in = as<HTMLInputElement>(e, html_names::kInput)) return in->matchesCheckedPseudo();
      if (auto* o = as<HTMLOptionElement>(e, html_names::kOption)) return o->selected();
      return false;
    case PS::Indeterminate:
      if (auto* in = as<HTMLInputElement>(e, html_names::kInput)) return in->matchesIndeterminatePseudo();
      if (auto* p = as<HTMLProgressElement>(e, html_names::kProgress)) return p->matchesIndeterminatePseudo();
      return false;
    case PS::Default:
      if (auto* in = as<HTMLInputElement>(e, html_names::kInput)) return in->matchesDefaultPseudo();
      if (auto* b = as<HTMLButtonElement>(e, html_names::kButton)) return b->matchesDefaultPseudo();
      if (isHTMLTag(&e, html_names::kOption)) return hasAttr(e, attr_names::kSelected);
      return false;
    case PS::Disabled:
    case PS::Enabled: {
      bool applies = false, disabled = false;
      if (isHTMLTag(&e, html_names::kOption) || isHTMLTag(&e, html_names::kOptgroup)) {
        applies = true;
        disabled = e.isDisabledFormControl();
      } else if (listed) {
        applies = !isHTMLTag(&e, html_names::kOutput);
        disabled = listed->isActuallyDisabled();
      }
      return applies && (state == PS::Disabled) == disabled;
    }
    case PS::Valid:
    case PS::Invalid: {
      bool valid;
      if (isHTMLTag(&e, html_names::kForm)) {
        valid = true;
        for (HTMLFormControlElement* c : static_cast<const HTMLFormElement&>(e).controls())
          if (!c->isBarredFromConstraintValidation() && c->validityBits() != 0) valid = false;
      } else if (isHTMLTag(&e, html_names::kFieldset)) {
        return e.matchesValidityPseudo(state == PS::Valid);
      } else if (listed && !listed->isBarredFromConstraintValidation()) {
        valid = listed->validityBits() == 0;
      } else return false;
      return valid == (state == PS::Valid);
    }
    case PS::UserValid:
    case PS::UserInvalid:
      if (!listed || listed->isBarredFromConstraintValidation() || !listed->userInteracted()) return false;
      return (listed->validityBits() == 0) == (state == PS::UserValid);
    case PS::InRange:
    case PS::OutOfRange: {
      auto* in = as<HTMLInputElement>(e, html_names::kInput);
      if (!in || !in->hasRangeLimitation() || in->isBarredFromConstraintValidation()) return false;
      return in->isOutOfRange() == (state == PS::OutOfRange);
    }
    case PS::Required:
    case PS::Optional: {
      bool applies = false;
      if (auto* in = as<HTMLInputElement>(e, html_names::kInput)) applies = requiredApplies(in->inputType());
      else applies = isHTMLTag(&e, html_names::kSelect) || isHTMLTag(&e, html_names::kTextarea);
      return applies && hasAttr(e, attr_names::kRequired) == (state == PS::Required);
    }
    case PS::ReadWrite:
    case PS::ReadOnly: {
      bool rw = e.matchesReadWritePseudo() || static_cast<const HTMLElement&>(e).isContentEditable();
      return rw == (state == PS::ReadWrite);
    }
    case PS::PlaceholderShown:
      if (auto* in = as<HTMLInputElement>(e, html_names::kInput)) return in->placeholderShown();
      if (auto* t = as<HTMLTextAreaElement>(e, html_names::kTextarea)) return t->placeholderShown();
      return false;
    default: return false;
  }
}

}  // namespace web::html::forms
