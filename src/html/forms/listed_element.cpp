#include "html/forms/listed_element.h"

#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "html/elements/forms/html_form_element.h"
#include "html/forms/form_support.h"

namespace web::html {

using namespace forms;

// Defined in elements/forms/form_associated_custom.cpp.
ListedElement* formAssociatedListed(dom::Element& e);

// --- ValidityState ---------------------------------------------------------------------------------------------------

bool ValidityState::has(ValidityBit bit) const { return owner_ && (owner_->validityBits() & bit); }
bool ValidityState::valid() const { return !owner_ || owner_->validityBits() == 0; }
const ScriptWrappable* ValidityState::wrapperOwner() const { return owner_ ? &owner_->listedHost() : nullptr; }

uint16_t ValidityStateFlags::bits() const {
  return (valueMissing ? kValueMissing : 0) | (typeMismatch ? kTypeMismatch : 0) | (patternMismatch ? kPatternMismatch : 0) |
         (tooLong ? kTooLong : 0) | (tooShort ? kTooShort : 0) | (rangeUnderflow ? kRangeUnderflow : 0) |
         (rangeOverflow ? kRangeOverflow : 0) | (stepMismatch ? kStepMismatch : 0) | (badInput ? kBadInput : 0) |
         (customError ? kCustomError : 0);
}

// --- ListedElement ---------------------------------------------------------------------------------------------------

ListedElement::~ListedElement() {
  if (validity_) validity_->detach();
}

namespace {
// <object> is a listed element (HTML §4.10.2) that is always barred from validation; it only needs a form owner. A
// stateless scratch object answers for whichever object is asked about.
class ObjectListed final : public ListedElement {
 public:
  using ListedElement::ListedElement;
  bool isBarredFromConstraintValidation() const override { return true; }
};
}  // namespace

ListedElement* listedElementOf(dom::Element& e) {
  if (!e.isHTMLElement()) return nullptr;
  if (isHTMLTag(&e, html_names::kObject)) {
    static ObjectListed* scratch = new ObjectListed(e);
    scratch->rebindHost(e);
    return scratch;
  }
  if (static_cast<HTMLElement&>(e).isFormControlElement()) return static_cast<HTMLFormControlElement*>(static_cast<HTMLElement*>(&e));
  return formAssociatedListed(e);
}

bool isBuiltInControl(const dom::Element& e) { return e.isHTMLElement() && static_cast<const HTMLElement&>(e).isFormControlElement(); }

HTMLFormElement* nearestFormAncestor(const dom::Element& e) {
  for (dom::Element* p = e.parentElement(); p; p = p->parentElement())
    if (isHTMLTag(p, html_names::kForm)) return static_cast<HTMLFormElement*>(p);
  return nullptr;
}

HTMLFormElement* ListedElement::formOwner() const {
  if (HTMLFormElement* parser = parserOwner_.get()) return parser;
  const dom::Element& e = *host_;
  // §4.10.18.3 "reset the form owner" step 4: a connected `form` attribute names a form in the element's tree.
  if (e.isConnected()) {
    const AtomicString& id = e.getAttribute(qa(attr_names::kForm));
    if (!id.isNull()) {
      dom::Element* target = e.treeScope().getElementById(id);
      if (isHTMLTag(target, html_names::kForm)) return static_cast<HTMLFormElement*>(target);
    }
  }
  return nearestFormAncestor(e);  // step 5
}

void ListedElement::setParserFormOwner(HTMLFormElement* form) { parserOwner_ = form ? form->weakPtr() : WeakPtr<HTMLFormElement>(); }

namespace {
// HTML section 4.16.3 :default for a form's default button (the first submit button in tree order): when a submit button
// arrives in, leaves or moves between forms, the default button of the forms involved may have changed hands. The first
// two submit buttons of the form cover both sides of the change (the new default and the one it displaced or replaced);
// notifying a button whose state did not change only costs an invalidation.
void notifyDefaultButtons(HTMLFormElement* form) {
  if (!form) return;
  int notified = 0;
  for (HTMLFormControlElement* c : form->controls()) {
    if (!c->isSubmitButton()) continue;
    pseudoChanged(*c, dom::PseudoState::Default);
    if (++notified == 2) break;
  }
}
}  // namespace

void ListedElement::ancestorChainChanged(bool inserted) {
  // "Parser inserted" ends when a script inserts or removes the element (insertion and removal steps).
  if (parserOwner_.get() && (!inserted || !host_->createdByParser())) parserOwner_.reset();
  HTMLFormElement* previous = lastFormOwner_.get();
  HTMLFormElement* now = formOwner();
  lastFormOwner_ = now ? now->weakPtr() : WeakPtr<HTMLFormElement>();
  if (isBuiltInControl(*host_) && static_cast<HTMLFormControlElement*>(static_cast<HTMLElement*>(host_))->isSubmitButton()) {
    pseudoChanged(*host_, dom::PseudoState::Default);
    notifyDefaultButtons(previous);
    if (now != previous) notifyDefaultButtons(now);
  }
  formOwnerChanged();
  validityChanged();
}

bool ListedElement::hasDisabledAttribute() const { return hasAttr(*host_, attr_names::kDisabled); }

bool ListedElement::isActuallyDisabled() const {
  if (hasDisabledAttribute()) return true;
  // A disabled fieldset ancestor disables its descendants, except those in its first legend child (§4.10.18.5).
  const dom::Element* child = host_;
  for (dom::Element* p = host_->parentElement(); p; child = p, p = p->parentElement()) {
    if (!isHTMLTag(p, html_names::kFieldset) || !hasAttr(*p, attr_names::kDisabled)) continue;
    const dom::Element* firstLegend = nullptr;
    for (dom::Element* c = dom::ElementTraversal::firstChild(*p); c; c = dom::ElementTraversal::nextSibling(*c))
      if (isHTMLTag(c, html_names::kLegend)) {
        firstLegend = c;
        break;
      }
    if (child != firstLegend) return true;
  }
  return false;
}

bool ListedElement::isBarredFromConstraintValidation() const {
  if (isActuallyDisabled()) return true;
  for (dom::Element* p = host_->parentElement(); p; p = p->parentElement())
    if (isHTMLTag(p, html_names::kDatalist)) return true;
  return false;
}

uint16_t ListedElement::validityBits() const {
  uint16_t bits = computeValidity();
  if (!customMessage_.isEmpty()) bits |= kCustomError;
  return bits;
}

String ListedElement::messageFor(ValidityBit bit) const {
  switch (bit) {
    case kValueMissing: return "Please fill out this field.";
    case kTypeMismatch: return "Please match the requested format.";
    case kPatternMismatch: return "Please match the requested format.";
    case kTooLong: return "Please shorten this text.";
    case kTooShort: return "Please lengthen this text.";
    case kRangeUnderflow: return "Value is too small.";
    case kRangeOverflow: return "Value is too large.";
    case kStepMismatch: return "Please enter a valid value.";
    case kBadInput: return "Please enter a valid value.";
    default: return customMessage_;
  }
}

String ListedElement::validationMessage() const {
  if (isBarredFromConstraintValidation()) return String::emptyString();
  if (!customMessage_.isEmpty()) return customMessage_;
  uint16_t bits = computeValidity();
  for (uint16_t bit = 1; bit < kCustomError; bit <<= 1)
    if (bits & bit) return messageFor(static_cast<ValidityBit>(bit));
  return String::emptyString();
}

bool ListedElement::checkValidity() {
  // §4.10.20.3 "statically validate the constraints" for one element: fire a cancelable invalid event when it is invalid.
  if (isBarredFromConstraintValidation() || validityBits() == 0) return true;
  fireEvent(*host_, "invalid", false, true);
  return false;
}

bool ListedElement::reportValidity() {
  if (isBarredFromConstraintValidation() || validityBits() == 0) return true;
  RefPtr<dom::Element> keep(host_);
  if (fireEvent(*host_, "invalid", false, true) && keep->isConnected() && keep->isFocusable()) {
    // "Report the problems": there is no bubble to show; Chrome focuses the control.
    if (dom::DocumentHost* h = keep->document().host()) h->requestFocusChange(keep.get());
    else keep->document().setFocusedElement(keep);
  }
  return false;
}

void ListedElement::rebindHost(dom::Element& host) {
  scratch_ = true;
  if (host_ == &host) return;
  host_ = &host;
  parserOwner_.reset();
  customMessage_ = String();
  userInteracted_ = false;
  if (validity_) validity_->detach();
  validity_.reset();
}

void ListedElement::setCustomValidity(const String& message) {
  if (scratch_) return;  // no per-element state to keep (see rebindHost)
  customMessage_ = message;
  validityChanged();
}

RefPtr<ValidityState> ListedElement::validityState() {
  if (!validity_) validity_ = makeRef<ValidityState>(*this);
  return validity_;
}

void ListedElement::setUserInteracted() {
  if (scratch_ || userInteracted_) return;
  userInteracted_ = true;
  validityChanged();
}

void ListedElement::validityChanged() {
  if (!host_->document().renderingHost()) return;
  for (dom::PseudoState s : {dom::PseudoState::Valid, dom::PseudoState::Invalid, dom::PseudoState::UserValid, dom::PseudoState::UserInvalid,
                             dom::PseudoState::InRange, dom::PseudoState::OutOfRange})
    pseudoChanged(*host_, s);
}

}  // namespace web::html
