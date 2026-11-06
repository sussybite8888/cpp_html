// Form-associated custom elements (HTML §4.13.7 / §4.10.18.x): the form association, submission value and validity
// that ElementInternals adds to a custom element defined with formAssociated = true. The ListedElement lives in
// ElementInternals::formAssociationData(). Owner: html-forms-dom.
#pragma once

#include <optional>

#include "dom/custom_elements.h"
#include "html/forms/entry_list.h"
#include "html/forms/listed_element.h"

namespace web::html {

class HTMLFormElement;

class FormAssociatedData final : public RefCounted<FormAssociatedData>, public ListedElement {
 public:
  explicit FormAssociatedData(dom::Element& element) : ListedElement(element) {}
  // setValidity() (§4.13.7.x): the flags, the message and the anchor element.
  void setValidity(const ValidityStateFlags& flags, const std::optional<String>& message, dom::Element* anchor, ExceptionState& es);
  // setFormValue(): a string, or entries (a FormData / File value arrives through the webapi glue). nullopt = no value.
  void setSubmissionValue(std::optional<String> value) {
    entries_.clear();
    valueString_ = std::move(value);
  }
  void setSubmissionEntries(std::vector<FormDataEntry> entries) {
    valueString_.reset();
    entries_ = std::move(entries);
  }
  uint16_t computeValidity() const override { return flags_; }
  String validationMessage() const override;
  void appendEntries(std::vector<FormDataEntry>& out) const;

 private:
  uint16_t flags_ = 0;
  String message_;
  RefPtr<dom::Element> anchor_;
  std::optional<String> valueString_;
  std::vector<FormDataEntry> entries_;
};

// §4.13.7: an autonomous or customized element whose definition has formAssociated set.
bool isFormAssociatedCustomElement(const dom::Element& e);
void appendFormAssociatedEntries(dom::Element& e, std::vector<FormDataEntry>& out);

// ElementInternals members the manifest binds as free functions (the object comes first). They throw NotSupportedError
// when the element is not form-associated (§4.13.7.1).
HTMLFormElement* internalsForm(dom::ElementInternals& internals, ExceptionState& es);
bool internalsWillValidate(dom::ElementInternals& internals, ExceptionState& es);
RefPtr<ValidityState> internalsValidity(dom::ElementInternals& internals, ExceptionState& es);
String internalsValidationMessage(dom::ElementInternals& internals, ExceptionState& es);
bool internalsCheckValidity(dom::ElementInternals& internals, ExceptionState& es);
bool internalsReportValidity(dom::ElementInternals& internals, ExceptionState& es);
RefPtr<dom::NodeList> internalsLabels(dom::ElementInternals& internals, ExceptionState& es);
void internalsSetFormValue(dom::ElementInternals& internals, const std::optional<String>& value, ExceptionState& es);
// setFormValue(File | FormData): the webapi glue (bindings/custom) builds the entries. With `nameFromAttribute` (a File
// value) every entry takes the host's name attribute and an empty name contributes nothing (HTML §4.13.7.3).
void internalsSetFormEntries(dom::ElementInternals& internals, std::vector<FormDataEntry> entries, bool nameFromAttribute, ExceptionState& es);
// setFormValue(value, state): the optional restore state is accepted and not kept (no form restoration, HTML §4.13.7.1).
inline void internalsSetFormValue(dom::ElementInternals& internals, const std::optional<String>& value, const std::optional<String>&,
                                  ExceptionState& es) {
  internalsSetFormValue(internals, value, es);
}
void internalsSetValidity(dom::ElementInternals& internals, const ValidityStateFlags& flags, const std::optional<String>& message,
                          dom::Element* anchor, ExceptionState& es);

// Installs the upgrade hook (reset the form owner, formAssociatedCallback, formDisabledCallback).
void installFormAssociatedHooks();

}  // namespace web::html
