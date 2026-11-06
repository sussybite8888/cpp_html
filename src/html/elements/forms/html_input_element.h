// HTMLInputElement (HTML §4.10.5): the 22 input type states, value modes and sanitization, checkedness and radio
// groups, the numeric/date value APIs and stepping, selection APIs, constraint validation and activation behavior.
// Owner: html-forms-dom.
#pragma once

#include <optional>

#include "html/elements/forms/html_form_element.h"
#include "html/forms/form_ua_shadow.h"
#include "html/forms/input_types.h"
#include "html/forms/text_selection.h"

namespace web::html {

class HTMLDataListElement;

class HTMLInputElement final : public HTMLFormControlElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLInputElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLInputElement() override;

  // --- IDL ----------------------------------------------------------------------------------------------------------
  String type() const;  // the state's keyword
  void setType(const String& v);
  String value() const;
  void setValue(const String& v, ExceptionState& es);
  bool checked() const { return checked_; }
  void setChecked(bool v);
  bool indeterminate() const { return indeterminate_; }
  void setIndeterminate(bool v);
  String autocomplete() const;
  void setAutocomplete(const String& v);
  String popoverTargetAction() const;
  void setPopoverTargetAction(const String& v);
  String colorSpace() const;
  void setColorSpace(const String& v);
  String formAction() const;
  void setFormAction(const String& v);
  String formEnctype() const;
  void setFormEnctype(const String& v);
  String formMethod() const;
  void setFormMethod(const String& v);
  uint32_t width() const;
  void setWidth(uint32_t v);
  uint32_t height() const;
  void setHeight(uint32_t v);
  // HTML §4.10.5.3.2 The size attribute: "limited to only positive numbers with fallback", default 20; setting 0 throws IndexSizeError (Chrome).
  unsigned size() const;
  void setSize(unsigned v, ExceptionState& es);
  long maxLength() const;  // [ReflectNonNegative]: -1 when absent
  void setMaxLength(long v, ExceptionState& es);
  long minLength() const;
  void setMinLength(long v, ExceptionState& es);
  String src() const;
  void setSrc(const String& v);
  HTMLDataListElement* list() const;
  double valueAsNumber() const;  // NaN when the type has none or the value is invalid
  void setValueAsNumber(double v, ExceptionState& es);
  // valueAsDate in milliseconds since the epoch (NaN: null); the Date <-> number glue belongs to the JS binding.
  double valueAsDateMs() const;
  void setValueAsDateMs(double ms, bool isNull, ExceptionState& es);
  void stepUp(int n, ExceptionState& es) { step(n, es); }
  void stepDown(int n, ExceptionState& es) { step(-n, es); }
  void showPicker(ExceptionState& es);
  RefPtr<dom::NodeList> labels();
  // Selection (§4.10.18.6): null for the types it does not apply to.
  void select();
  std::optional<uint32_t> selectionStart() const;
  void setSelectionStart(std::optional<uint32_t> v, ExceptionState& es);
  std::optional<uint32_t> selectionEnd() const;
  void setSelectionEnd(std::optional<uint32_t> v, ExceptionState& es);
  String selectionDirection() const;  // null for the types it does not apply to
  void setSelectionDirection(const String& v, ExceptionState& es);
  void setRangeText(const String& replacement, ExceptionState& es);
  void setRangeText(const String& replacement, uint32_t start, uint32_t end, SelectionMode mode, ExceptionState& es);
  void setSelectionRange(uint32_t start, uint32_t end, const std::optional<String>& direction, ExceptionState& es);

  // --- engine API -------------------------------------------------------------------------------------------------
  forms::InputType inputType() const { return type_; }
  bool valueDirty() const { return dirtyValue_; }
  // The user edits the text (editing layer): sets the value as a user edit, marks the control user-interacted and fires `input`.
  void setValueFromUserEdit(const String& v);
  // Fires `change` when the value differs from the one last committed (blur or Enter).
  void commitValueChange();
  // The number the user typed that does not parse (type=number): flags badInput.
  void setBadInput(bool v);
  // Image buttons: where the click happened, relative to the image (§4.10.5.1.18).
  void setImageClickPoint(int x, int y) { clickX_ = x, clickY_ = y; }
  // The radio buttons in this one's group (§4.10.5.1.19), including itself.
  std::vector<HTMLInputElement*> radioGroup() const;
  // Whether the control accepts user edits (not disabled, not readonly where readonly applies).
  bool isMutable() const;
  // The text a text field shows: the value (password masking is done by style).
  bool placeholderShown() const;
  // Range / progress-like ratio of the value inside [min, max] (type=range thumb position).
  double valueRatio() const;
  // The step range of this control (nullopt for types without one).
  std::optional<forms::StepRange> stepRange() const;
  // For :in-range / :out-of-range (§4.10.5.2.x "has a range limitation").
  bool hasRangeLimitation() const;
  bool isOutOfRange() const;
  bool isDefaultButton() const;  // :default for submit buttons
  // HTML §3.2.6.1 "auto directionality form-associated elements": dir=auto reads the value of the text-like input states.
  bool autoDirectionalityControlValue(String& out) const override {
    switch (type_) {
      case forms::InputType::Hidden: case forms::InputType::Text: case forms::InputType::Search: case forms::InputType::Tel:
      case forms::InputType::Url: case forms::InputType::Email: case forms::InputType::Password: case forms::InputType::Submit:
      case forms::InputType::Reset: case forms::InputType::Button:
        out = value();
        return true;
      default: return false;
    }
  }
  bool matchesCheckedPseudo() const { return checked_ && (type_ == forms::InputType::Checkbox || type_ == forms::InputType::Radio); }
  bool matchesIndeterminatePseudo() const;
  bool matchesDefaultPseudo() const;

  // --- HTMLFormControlElement ---------------------------------------------------------------------------------------
  bool isSubmittable() const override { return type_ != forms::InputType::Reset && type_ != forms::InputType::Button; }
  bool isResettable() const override { return true; }
  bool isSubmitButton() const override { return forms::isSubmitButtonType(type_); }
  bool isButtonForForm() const override { return forms::isButtonType(type_); }
  void appendEntries(std::vector<FormDataEntry>& out, const dom::Element* submitter, const String& encoding) const override;
  void resetControl() override;
  void ensureUserAgentShadowTree() override;
  bool isBarredFromConstraintValidation() const override;
  uint16_t computeValidity() const override;
  String messageFor(ValidityBit bit) const override;
  bool isLabelable() const override { return type_ != forms::InputType::Hidden; }
  bool isFocusableByDefault() const override { return type_ != forms::InputType::Hidden; }
  bool matchesReadWritePseudo() const override;
  bool isReplacedElement() const override { return type_ == forms::InputType::Image; }
  // Activation behavior (§4.10.5.1.x): checkbox and radio toggle, buttons submit or reset.
  bool hasActivationBehavior() const override;
  void legacyPreActivationBehavior() override;
  void legacyCanceledActivationBehavior() override;
  void activationBehavior(dom::Event& event) override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void cloneNonAttributePropertiesFrom(const dom::Element& source) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 private:
  forms::RangeAttributes rangeAttributes() const;
  String sanitize(const String& v) const;
  String defaultValueString() const;
  void step(int n, ExceptionState& es);
  void typeChanged(forms::InputType oldType);
  void valueChanged(bool moveCursorToEnd);  // refresh the shadow tree and pseudo-classes after the value changed
  void setCheckedInternal(bool v, bool dirty);
  void uncheckOthersInGroup();
  void syncShadowText();
  bool selectionApplies() const { return forms::selectionApplies(type_); }

  forms::InputType type_ = forms::InputType::Text;
  String value_;
  bool dirtyValue_ = false, userEdited_ = false, checked_ = false, dirtyChecked_ = false, indeterminate_ = false, badInput_ = false;
  bool checkedBeforeActivation_ = false, indeterminateBeforeActivation_ = false, activationChanged_ = false;
  RefPtr<HTMLInputElement> previouslyCheckedRadio_;
  TextSelection selection_;
  String committedValue_;
  int clickX_ = 0, clickY_ = 0;
  forms::TextControlShadow shadow_;
  bool shadowBuilt_ = false;
};

}  // namespace web::html
