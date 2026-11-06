// Listed elements (HTML §4.10.2): form owner association (§4.10.18.3), disabled state through fieldsets, the constraint
// validation API (§4.10.20) with ValidityState, and the user-interaction flag behind :user-valid / :user-invalid. It is a
// mixin: HTMLFormControlElement (button fieldset input output select textarea) derives from it, and form-associated custom
// elements get one through ElementInternals (form_associated_custom.cpp). Owner: html-forms-dom.
#pragma once

#include <cstdint>

#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "dom/element.h"

namespace web::html {

class HTMLFormElement;

// ValidityState flag bits (§4.10.20.2).
enum ValidityBit : uint16_t {
  kValueMissing = 1, kTypeMismatch = 2, kPatternMismatch = 4, kTooLong = 8, kTooShort = 16, kRangeUnderflow = 32,
  kRangeOverflow = 64, kStepMismatch = 128, kBadInput = 256, kCustomError = 512
};

class ListedElement;

// ValidityState (§4.10.20.2): a live view of its element's validity flags.
class ValidityState final : public RefCounted<ValidityState>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit ValidityState(ListedElement& owner) : owner_(&owner) {}
  void detach() { owner_ = nullptr; }
  bool valueMissing() const { return has(kValueMissing); }
  bool typeMismatch() const { return has(kTypeMismatch); }
  bool patternMismatch() const { return has(kPatternMismatch); }
  bool tooLong() const { return has(kTooLong); }
  bool tooShort() const { return has(kTooShort); }
  bool rangeUnderflow() const { return has(kRangeUnderflow); }
  bool rangeOverflow() const { return has(kRangeOverflow); }
  bool stepMismatch() const { return has(kStepMismatch); }
  bool badInput() const { return has(kBadInput); }
  bool customError() const { return has(kCustomError); }
  bool valid() const;
  const ScriptWrappable* wrapperOwner() const override;

 private:
  bool has(ValidityBit bit) const;
  ListedElement* owner_;
};

// The ValidityStateFlags dictionary of ElementInternals.setValidity().
struct ValidityStateFlags {
  bool valueMissing = false, typeMismatch = false, patternMismatch = false, tooLong = false, tooShort = false,
       rangeUnderflow = false, rangeOverflow = false, stepMismatch = false, badInput = false, customError = false;
  uint16_t bits() const;
};

class ListedElement {
 public:
  explicit ListedElement(dom::Element& host) : host_(&host) {}
  virtual ~ListedElement();
  ListedElement(const ListedElement&) = delete;
  ListedElement& operator=(const ListedElement&) = delete;
  dom::Element& listedHost() const { return *host_; }

  // --- form owner (§4.10.18.3) ---------------------------------------------------------------------------------
  // The form owner, resolved from the current tree: the parser's form element pointer while it applies, else the
  // element named by a connected `form` attribute, else the nearest form ancestor.
  HTMLFormElement* formOwner() const;
  // Parser "create an element for the token" step 15: associate with the form element pointer and set the
  // parser inserted flag. The association ends when the element is next inserted by script or removed.
  void setParserFormOwner(HTMLFormElement* form);
  void ancestorChainChanged(bool inserted);

  // --- disabled (§4.10.18.5 / fieldset) -------------------------------------------------------------------------
  virtual bool hasDisabledAttribute() const;
  // The disabled attribute, or a disabled fieldset ancestor that does not contain the element in its first legend.
  bool isActuallyDisabled() const;

  // --- constraint validation (§4.10.20) ----------------------------------------------------------------------
  // "Barred from constraint validation" (§4.10.20.1).
  virtual bool isBarredFromConstraintValidation() const;
  bool willValidate() const { return !isBarredFromConstraintValidation(); }
  // The validity flags other than customError.
  virtual uint16_t computeValidity() const { return 0; }
  uint16_t validityBits() const;
  bool isValid() const { return validityBits() == 0; }
  // Chrome's localized (en-US) validation message for the first failing flag; "" when valid.
  virtual String validationMessage() const;
  // "Check the validity" (fires a cancelable `invalid` event when invalid) / "report the validity".
  bool checkValidity();
  bool reportValidity();
  void setCustomValidity(const String& message);
  const String& customValidityMessage() const { return customMessage_; }
  RefPtr<ValidityState> validityState();
  virtual String messageFor(ValidityBit bit) const;

  // --- user validity (:user-valid / :user-invalid, Selectors 4 §... "user interaction") ---------------------
  bool userInteracted() const { return userInteracted_; }
  void setUserInteracted();

  // Called when the element's ancestors or `form` attribute changed.
  virtual void formOwnerChanged() {}
  // Points a shared scratch listed element at another host (<object>, form-associated custom elements without
  // internals). A scratch keeps no per-element state: switching hosts drops it, and mutators are no-ops on it.
  void rebindHost(dom::Element& host);
  bool isScratch() const { return scratch_; }
  // Pseudo-class refresh helper: reports :valid/:invalid/:user-* changes.
  void validityChanged();

 private:
  dom::Element* host_;
  WeakPtr<HTMLFormElement> parserOwner_;
  WeakPtr<HTMLFormElement> lastFormOwner_;  // the form owner when the ancestor chain last changed (:default bookkeeping)
  String customMessage_;
  RefPtr<ValidityState> validity_;
  bool userInteracted_ = false;
  bool scratch_ = false;
};

// The ListedElement of `e`: a built-in form control, or a form-associated custom element with attached internals.
ListedElement* listedElementOf(dom::Element& e);
// True for elements that are listed and submittable-or-resettable form controls (not img/object).
bool isBuiltInControl(const dom::Element& e);

}  // namespace web::html
