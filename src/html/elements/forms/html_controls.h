// HTMLButtonElement (§4.10.6), HTMLLabelElement (§4.10.4), HTMLOutputElement (§4.10.12), HTMLProgressElement
// (§4.10.13), HTMLMeterElement (§4.10.14), HTMLFieldSetElement (§4.10.15) and HTMLLegendElement (§4.10.16).
// Owner: html-forms-dom.
#pragma once

#include "html/elements/forms/html_form_element.h"

namespace web::html {

// The command steps of an invoker (HTML §4.10.6.x commandfor/command): installed by html-interactive-scripting, which
// owns dialog, popover and details. Called after the `command` event was not canceled.
using CommandHandler = void (*)(dom::Element& target, const String& command, dom::Element& source);
void setCommandHandler(CommandHandler handler);

class HTMLButtonElement final : public HTMLFormControlElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLButtonElement(dom::Document& document, const dom::QualifiedName& name) : HTMLFormControlElement(document, name) {}
  String type() const;  // "submit" | "reset" | "button"
  void setType(const String& v);
  String command() const;
  void setCommand(const String& v);
  String popoverTargetAction() const;
  void setPopoverTargetAction(const String& v);
  dom::Element* commandForElement() const;
  String formAction() const;
  void setFormAction(const String& v);
  String formEnctype() const;
  void setFormEnctype(const String& v);
  String formMethod() const;
  void setFormMethod(const String& v);

  bool isSubmittable() const override { return true; }
  bool isSubmitButton() const override { return type() == "submit"; }
  bool isButtonForForm() const override { return true; }
  void appendEntries(std::vector<FormDataEntry>& out, const dom::Element* submitter, const String& encoding) const override;
  bool isBarredFromConstraintValidation() const override;
  bool hasActivationBehavior() const override { return !isActuallyDisabled(); }
  void activationBehavior(dom::Event& event) override;
  bool matchesDefaultPseudo() const;
  void attributeChanged(const dom::AttributeModification& mod) override;
};

class HTMLLabelElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLLabelElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  HTMLFormElement* form() const;
  dom::Element* control() { return labeledControlOf(*this); }
  bool hasActivationBehavior() const override { return true; }
  void activationBehavior(dom::Event& event) override;
};

class HTMLOutputElement final : public HTMLFormControlElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLOutputElement(dom::Document& document, const dom::QualifiedName& name) : HTMLFormControlElement(document, name) {}
  RefPtr<dom::DOMTokenList> htmlFor();
  String type() const { return "output"; }
  String defaultValue() const;
  void setDefaultValue(const String& v);
  String value() const;
  void setValue(const String& v);

  bool isResettable() const override { return true; }
  void resetControl() override;
  bool isBarredFromConstraintValidation() const override { return true; }
  bool hasDisabledAttribute() const override { return false; }
  bool isFocusableByDefault() const override { return false; }
  void childrenChanged(const ChildrenChange& change) override;

 private:
  RefPtr<dom::DOMTokenList> htmlFor_;
  bool defaultMode_ = true;  // §4.10.12: "default value override" unset
  String defaultOverride_;
  bool settingValue_ = false;
};

class HTMLProgressElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLProgressElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  double value() const;
  void setValue(double v);
  double max() const;
  void setMax(double v, ExceptionState& es);
  double position() const;  // -1 when indeterminate
  RefPtr<dom::NodeList> labels();
  bool isLabelable() const override { return true; }
  bool matchesIndeterminatePseudo() const { return !hasValue(); }
  void ensureUserAgentShadowTree();
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;

 private:
  bool hasValue() const;
  RefPtr<dom::NodeList> labels_;
};

class HTMLMeterElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLMeterElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  double value() const;
  double min() const;
  double max() const;
  double low() const;
  double high() const;
  double optimum() const;
  void setValue(double v);
  void setMin(double v);
  void setMax(double v);
  void setLow(double v);
  void setHigh(double v);
  void setOptimum(double v);
  RefPtr<dom::NodeList> labels();
  // §4.10.14: which gauge region the value falls in, as Blink's shadow pseudo ids name them.
  const char* gaugeRegionPseudo() const;
  bool isLabelable() const override { return true; }
  void ensureUserAgentShadowTree();
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;

 private:
  RefPtr<dom::NodeList> labels_;
};

class HTMLFieldSetElement final : public HTMLFormControlElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLFieldSetElement(dom::Document& document, const dom::QualifiedName& name) : HTMLFormControlElement(document, name) {}
  String type() const { return "fieldset"; }
  RefPtr<dom::HTMLCollection> elements();
  bool isBarredFromConstraintValidation() const override { return true; }
  bool isFocusableByDefault() const override { return false; }
  bool isLabelable() const override { return false; }
  bool matchesValidityPseudo(bool valid) const override;
  void attributeChanged(const dom::AttributeModification& mod) override;

 private:
  RefPtr<dom::HTMLCollection> elements_;
};

class HTMLLegendElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLLegendElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  HTMLFormElement* form() const;
};

}  // namespace web::html
