#include "dom/character_data.h"
#include "dom/node_traversal.h"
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

// Chrome's :disabled for option and optgroup (Blink HTMLOptionElement::IsDisabledFormControl): disabled by their own
// attribute, by an optgroup, or by the select they are in (which a disabled fieldset disables as well).
bool isDisabledOptionOrOptgroup(const dom::Element& e) {
  const dom::QualifiedName disabled = dom::QualifiedName::attribute("disabled");
  for (const dom::Element* a = &e; a; a = a->parentElement()) {
    if (isHTMLTag(a, html_names::kSelect)) return a->isDisabledFormControl();
    if ((isHTMLTag(a, html_names::kOption) || isHTMLTag(a, html_names::kOptgroup)) && a->hasAttribute(disabled)) return true;
  }
  return false;
}

// HTML section 4.16.3 :valid / :invalid for a form: every listed element owned by the form, form-associated custom
// elements included (they are not in HTMLFormElement::controls()).
bool formIsValid(const HTMLFormElement& form) {
  for (HTMLFormControlElement* c : form.controls())
    if (!c->isBarredFromConstraintValidation() && c->validityBits() != 0) return false;
  const dom::Node* root = form.getRootNode();
  for (const dom::Node* n = root; n; n = dom::NodeTraversal::next(*n)) {
    if (!n->isElementNode()) continue;
    auto& candidate = const_cast<dom::Element&>(static_cast<const dom::Element&>(*n));
    if (!isFormAssociatedCustomElement(candidate)) continue;
    ListedElement* custom = listedElementOf(candidate);
    if (custom && custom->formOwner() == &form && !custom->isBarredFromConstraintValidation() && custom->validityBits() != 0) return false;
  }
  return true;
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
      if (isHTMLTag(&e, html_names::kObject)) return false;  // Chrome: <object> is neither :enabled nor :disabled
      if (isHTMLTag(&e, html_names::kOption) || isHTMLTag(&e, html_names::kOptgroup)) {
        applies = true;
        disabled = isDisabledOptionOrOptgroup(e);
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
        valid = formIsValid(static_cast<const HTMLFormElement&>(e));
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
      if (!in || in->isBarredFromConstraintValidation()) return false;
      // Chrome (Blink IsInRange): a number or date input without a min or max is in range as well as one inside its limits;
      // :out-of-range only ever applies to a limited control.
      if (!in->hasRangeLimitation()) return state == PS::InRange && hasStepRange(in->inputType());
      return in->isOutOfRange() == (state == PS::OutOfRange);
    }
    case PS::Required:
    case PS::Optional: {
      bool applies = false, optionalOnly = false;
      if (auto* in = as<HTMLInputElement>(e, html_names::kInput)) {
        applies = requiredApplies(in->inputType());
        optionalOnly = !applies;  // Chrome (IsOptionalFormControl): types `required` does not apply to are :optional
      } else {
        applies = isHTMLTag(&e, html_names::kSelect) || isHTMLTag(&e, html_names::kTextarea);
        optionalOnly = isHTMLTag(&e, html_names::kButton);  // ... and so are buttons
      }
      if (optionalOnly) return state == PS::Optional;
      return applies && hasAttr(e, attr_names::kRequired) == (state == PS::Required);
    }
    case PS::ReadWrite:
    case PS::ReadOnly: {
      bool rw = e.matchesReadWritePseudo() || static_cast<const HTMLElement&>(e).isContentEditable();
      return rw == (state == PS::ReadWrite);
    }
    case PS::PlaceholderShown:
      // Chrome: the pseudo-class holds for a control whose value is empty and that has a placeholder attribute, an empty
      // one included (the placeholder box itself exists only for a non-empty text).
      if (auto* in = as<HTMLInputElement>(e, html_names::kInput))
        return placeholderApplies(in->inputType()) && hasAttr(e, attr_names::kPlaceholder) && in->value().isEmpty();
      if (auto* t = as<HTMLTextAreaElement>(e, html_names::kTextarea)) return hasAttr(e, attr_names::kPlaceholder) && t->value().isEmpty();
      return false;
    default: return false;
  }
}

}  // namespace web::html::forms
