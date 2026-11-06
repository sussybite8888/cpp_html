// HTMLTextAreaElement (HTML §4.10.11): raw value vs API value, default value from the child text, maxlength and
// minlength constraints, selection APIs. Owner: html-forms-dom.
#pragma once

#include <optional>

#include "html/elements/forms/html_form_element.h"
#include "html/forms/form_support.h"
#include "html/forms/form_ua_shadow.h"
#include "html/forms/text_selection.h"

namespace web::html {

class HTMLTextAreaElement final : public HTMLFormControlElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTextAreaElement(dom::Document& document, const dom::QualifiedName& name) : HTMLFormControlElement(document, name) {}

  String autocomplete() const;
  void setAutocomplete(const String& v);
  unsigned cols() const;  // [ReflectPositiveWithFallback, default 20]
  void setCols(unsigned v, ExceptionState& es);
  unsigned rows() const;  // default 2
  void setRows(unsigned v, ExceptionState& es);
  long maxLength() const;
  void setMaxLength(long v, ExceptionState& es);
  long minLength() const;
  void setMinLength(long v, ExceptionState& es);
  String type() const { return "textarea"; }
  String defaultValue() const;
  void setDefaultValue(const String& v);
  String value() const;  // the API value: the raw value with newlines normalized to LF
  // HTML §3.2.6.1: dir=auto on a textarea reads its value.
  bool autoDirectionalityControlValue(String& out) const override {
    out = value();
    return true;
  }
  void setValue(const String& v);
  unsigned textLength() const { return static_cast<unsigned>(value().length()); }
  void select();
  uint32_t selectionStart() const;
  void setSelectionStart(uint32_t v, ExceptionState& es);
  uint32_t selectionEnd() const;
  void setSelectionEnd(uint32_t v, ExceptionState& es);
  String selectionDirection() const { return selectionDirectionName(selection_.direction); }
  void setSelectionDirection(const String& v, ExceptionState& es);
  void setRangeText(const String& replacement, ExceptionState& es);
  void setRangeText(const String& replacement, uint32_t start, uint32_t end, SelectionMode mode, ExceptionState& es);
  void setSelectionRange(uint32_t start, uint32_t end, const std::optional<String>& direction, ExceptionState& es);

  // The editing layer's entry point (see HTMLInputElement::setValueFromUserEdit).
  void setValueFromUserEdit(const String& v);
  void commitValueChange();
  bool isMutable() const { return !isActuallyDisabled() && !forms::hasAttr(*this, attr_names::kReadonly); }
  bool placeholderShown() const { return !forms::attrString(*this, attr_names::kPlaceholder).isEmpty() && value().isEmpty(); }

  bool isSubmittable() const override { return true; }
  bool isResettable() const override { return true; }
  void appendEntries(std::vector<FormDataEntry>& out, const dom::Element* submitter, const String& encoding) const override;
  void resetControl() override;
  bool isBarredFromConstraintValidation() const override;
  uint16_t computeValidity() const override;
  String messageFor(ValidityBit bit) const override;
  bool matchesReadWritePseudo() const override { return isMutable(); }
  void ensureUserAgentShadowTree() override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  void childrenChanged(const ChildrenChange& change) override;
  void cloneNonAttributePropertiesFrom(const dom::Element& source) override;

 private:
  void valueChanged();
  void rebuildShadow();
  String raw_;
  bool dirty_ = false, userEdited_ = false;
  String committed_;
  TextSelection selection_;
  forms::TextControlShadow shadow_;
  bool shadowBuilt_ = false;
};

}  // namespace web::html
