#include "html/elements/forms/form_associated_custom.h"

#include "html/elements/forms/html_form_element.h"
#include "html/forms/form_support.h"

namespace web::html {

using namespace forms;

bool isFormAssociatedCustomElement(const dom::Element& e) {
  dom::CustomElementDefinition* def = e.customElementDefinition();
  return def && def->formAssociated && e.customElementState() == dom::Element::kCustom && e.isHTMLElement();
}

namespace {
// ElementInternals without attachInternals() still make the element listed: a scratch ListedElement answers owner
// queries (it has no state of its own to keep).
FormAssociatedData* dataFor(dom::Element& e) {
  if (dom::ElementInternals* internals = e.elementInternals()) {
    if (!internals->formAssociationData()) internals->setFormAssociationData(makeRef<FormAssociatedData>(e));
    return static_cast<FormAssociatedData*>(internals->formAssociationData());
  }
  static FormAssociatedData* scratch = new FormAssociatedData(e);
  scratch->rebindHost(e);
  return scratch;
}
}  // namespace

ListedElement* formAssociatedListed(dom::Element& e) { return isFormAssociatedCustomElement(e) ? dataFor(e) : nullptr; }

// HTML §4.13.7.4 ElementInternals.setValidity(flags, message, anchor).
void FormAssociatedData::setValidity(const ValidityStateFlags& flags, const std::optional<String>& message, dom::Element* anchor, ExceptionState& es) {
  uint16_t bits = flags.bits();
  if (bits && (!message || message->isEmpty())) {
    es.throwTypeError("The message must not be empty if any flag is true.");
    return;
  }
  if (anchor && (anchor == &listedHost() || !listedHost().isShadowIncludingInclusiveAncestorOf(*anchor))) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The anchor is not a shadow-including descendant of the element.");
    return;
  }
  flags_ = bits;
  message_ = bits ? *message : String::emptyString();
  anchor_ = bits ? anchor : nullptr;
  validityChanged();
}

String FormAssociatedData::validationMessage() const {
  if (isBarredFromConstraintValidation()) return String::emptyString();
  return flags_ ? message_ : String::emptyString();
}

// §4.13.7.3 setFormValue() supplies the entries this element contributes when the entry list is constructed (§4.10.21.4).
void FormAssociatedData::appendEntries(std::vector<FormDataEntry>& out) const {
  String name = attrString(listedHost(), attr_names::kName);
  if (!entries_.empty()) {
    for (const FormDataEntry& e : entries_) out.push_back(e);
  } else if (valueString_ && !name.isEmpty()) {
    FormDataEntry e;
    e.name = name;
    e.value = *valueString_;
    out.push_back(std::move(e));
  }
}

void appendFormAssociatedEntries(dom::Element& e, std::vector<FormDataEntry>& out) {
  if (isFormAssociatedCustomElement(e)) dataFor(e)->appendEntries(out);
}

namespace {
FormAssociatedData* checked(dom::ElementInternals& internals, ExceptionState& es) {
  dom::Element* target = internals.targetElement();
  if (!target || !isFormAssociatedCustomElement(*target)) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The target element is not a form-associated custom element.");
    return nullptr;
  }
  return dataFor(*target);
}
}  // namespace

// §4.13.7.2 ElementInternals getters: form, willValidate, validity, validationMessage, checkValidity(), reportValidity(), labels.
HTMLFormElement* internalsForm(dom::ElementInternals& i, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  return d ? d->formOwner() : nullptr;
}
bool internalsWillValidate(dom::ElementInternals& i, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  return d && d->willValidate();
}
RefPtr<ValidityState> internalsValidity(dom::ElementInternals& i, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  return d ? d->validityState() : nullptr;
}
String internalsValidationMessage(dom::ElementInternals& i, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  return d ? d->validationMessage() : String();
}
bool internalsCheckValidity(dom::ElementInternals& i, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  return !d || d->checkValidity();
}
bool internalsReportValidity(dom::ElementInternals& i, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  return !d || d->reportValidity();
}
RefPtr<dom::NodeList> internalsLabels(dom::ElementInternals& i, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  return d ? makeLabelsList(d->listedHost()) : nullptr;
}
// §4.13.7.3 setFormValue(); §4.13.7.4 setValidity().
void internalsSetFormValue(dom::ElementInternals& i, const std::optional<String>& value, ExceptionState& es) {
  if (FormAssociatedData* d = checked(i, es)) d->setSubmissionValue(value);
}
void internalsSetFormEntries(dom::ElementInternals& i, std::vector<FormDataEntry> entries, bool nameFromAttribute, ExceptionState& es) {
  FormAssociatedData* d = checked(i, es);
  if (!d) return;
  if (nameFromAttribute) {
    String name = attrString(d->listedHost(), attr_names::kName);
    if (name.isEmpty()) entries.clear();
    for (FormDataEntry& e : entries) e.name = name;
  }
  d->setSubmissionEntries(std::move(entries));
}
void internalsSetValidity(dom::ElementInternals& i, const ValidityStateFlags& flags, const std::optional<String>& message, dom::Element* anchor,
                          ExceptionState& es) {
  if (FormAssociatedData* d = checked(i, es)) d->setValidity(flags, message, anchor, es);
}

namespace {
void upgradeHook(dom::Element& element) {
  // HTML "upgrade an element" step 10: reset the form owner and report the association and the disabled state.
  FormAssociatedData* d = dataFor(element);
  if (HTMLFormElement* form = d->formOwner())
    dom::CustomElementReactionQueue::enqueueCallbackReaction(element, "formAssociatedCallback", std::vector<dom::CustomElementCallbackArg>{RefPtr<dom::Node>(form)});
  if (d->isActuallyDisabled())
    dom::CustomElementReactionQueue::enqueueCallbackReaction(element, "formDisabledCallback", std::vector<dom::CustomElementCallbackArg>{true});
}
}  // namespace

void installFormAssociatedHooks() { dom::setFormAssociatedUpgradeHook(&upgradeHook); }

}  // namespace web::html
