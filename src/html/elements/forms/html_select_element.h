// HTMLSelectElement, HTMLOptionElement, HTMLOptGroupElement, HTMLDataListElement, HTMLSelectedContentElement and
// HTMLOptionsCollection (HTML §4.10.7-§4.10.11, customizable select). Owner: html-forms-dom.
#pragma once

#include <optional>
#include <variant>

#include "dom/collections.h"
#include "html/elements/forms/html_form_element.h"

namespace web::dom {
class ExecutionContext;
}

namespace web::html {

class HTMLSelectElement;
class HTMLOptionElement;
class HTMLOptionsCollection;

class HTMLOptGroupElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLOptGroupElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isFormControl() const override { return true; }
  bool isDisabledFormControl() const override;
  void attributeChanged(const dom::AttributeModification& mod) override;
};

class HTMLDataListElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLDataListElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  RefPtr<dom::HTMLCollection> options();

 private:
  RefPtr<dom::HTMLCollection> options_;
};

// <selectedcontent> (customizable select): mirrors the selected option's content.
class HTMLSelectedContentElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLSelectedContentElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  void insertedInto(dom::ContainerNode& insertionPoint) override;
};

class HTMLOptionElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLOptionElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  // The Option() legacy factory function (§4.10.10).
  static RefPtr<HTMLOptionElement> createOption(dom::ExecutionContext& context, const String& text, const std::optional<String>& value,
                                                bool defaultSelected, bool selected, ExceptionState& es);

  HTMLFormElement* form() const;
  String label() const;
  void setLabel(const String& v);
  bool selected() const { return selectedness_; }
  void setSelected(bool v);
  String value() const;
  void setValue(const String& v);
  String text() const;  // stripped and collapsed child text content
  void setText(const String& v);
  int index() const;
  bool isDisabled() const;
  HTMLSelectElement* ownerSelect() const;
  // Internal selectedness (no select notification).
  void setSelectednessInternal(bool v);
  void clearDirtiness() { dirtiness_ = false; }
  void setDirty() { dirtiness_ = true; }
  bool dirtiness() const { return dirtiness_; }

  bool isFormControl() const override { return true; }
  bool isDisabledFormControl() const override { return isDisabled(); }
  void attributeChanged(const dom::AttributeModification& mod) override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void childrenChanged(const ChildrenChange& change) override;
  void cloneNonAttributePropertiesFrom(const dom::Element& source) override;

 private:
  bool selectedness_ = false, dirtiness_ = false;
};

class HTMLSelectElement final : public HTMLFormControlElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLSelectElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLSelectElement() override;
  using dom::Node::remove;

  // --- IDL ----------------------------------------------------------------------------------------------------------
  String autocomplete() const;
  void setAutocomplete(const String& v);
  String type() const { return isMultiple() ? "select-multiple" : "select-one"; }
  RefPtr<HTMLOptionsCollection> options();
  unsigned length();
  void setLength(unsigned v, ExceptionState& es);
  HTMLOptionElement* item(unsigned index);
  HTMLOptionElement* namedItem(const AtomicString& name);
  void setItem(unsigned index, HTMLOptionElement* option, ExceptionState& es);
  void add(dom::Element& element, dom::Node* before, ExceptionState& es);
  // The IDL form add((HTMLOptionElement or HTMLOptGroupElement) element, optional (HTMLElement or long)? before = null): a
  // `before` index selects the option at that index of the options list (HTML §4.10.7), out of range means the end.
  using AddElement = std::variant<RefPtr<HTMLOptionElement>, RefPtr<HTMLOptGroupElement>>;
  using AddBefore = std::optional<std::variant<RefPtr<HTMLElement>, int32_t>>;
  void add(const AddElement& element, const AddBefore& before, ExceptionState& es);
  void remove(int index);
  RefPtr<dom::HTMLCollection> selectedOptions();
  int selectedIndex();
  void setSelectedIndex(int v);
  String value();
  void setValue(const String& v);
  void showPicker(ExceptionState& es);

  // --- engine API -------------------------------------------------------------------------------------------------
  std::vector<HTMLOptionElement*> optionList() const;  // the list of options, in tree order
  bool isOptionOfThis(const dom::Element& e) const;
  // §4.10.7 display size: size attribute, else 4 for multiple and 1 otherwise.
  unsigned displaySize() const;
  bool isMultiple() const;
  bool usesMenuList() const { return !isMultiple() && displaySize() <= 1; }
  // §4.10.7 "selectedness setting algorithm": the options changed (inserted, removed, selectedness).
  void optionsChanged();
  // §4.10.7 "ask for a reset": an option became selected.
  void optionSelected(HTMLOptionElement& option);
  // Customizable select: copies the selected option's content into the <selectedcontent> element.
  void updateSelectedContent();
  // The placeholder label option (§4.10.7): the first option, with an empty value, when menu-list.
  HTMLOptionElement* placeholderLabelOption() const;
  // User interaction (the menu list picker or keyboard): selects `option` and fires input and change.
  void selectOptionByUser(HTMLOptionElement& option);

  bool isSelectElement() const override { return true; }
  bool isSubmittable() const override { return true; }
  bool isResettable() const override { return true; }
  void appendEntries(std::vector<FormDataEntry>& out, const dom::Element* submitter, const String& encoding) const override;
  void resetControl() override;
  uint16_t computeValidity() const override;
  String messageFor(ValidityBit bit) const override;
  bool matchesReadWritePseudo() const override { return false; }
  void ensureUserAgentShadowTree() override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  void childrenChanged(const ChildrenChange& change) override;
  bool isInteractiveContent() const override { return true; }

 private:
  void setSelectednessOf(HTMLOptionElement* only);  // selects `only`, deselects the rest
  RefPtr<HTMLOptionsCollection> options_;
  RefPtr<dom::HTMLCollection> selectedOptions_;
  bool updating_ = false;
};

// select.options (HTMLOptionsCollection): a live collection of the select's options with the length, indexed-setter,
// add/remove and selectedIndex extensions.
class HTMLOptionsCollection final : public dom::HTMLCollection {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit HTMLOptionsCollection(HTMLSelectElement& select);
  void selectDestroyed() { select_ = nullptr; }
  void setLength(unsigned v, ExceptionState& es) {
    if (select_) select_->setLength(v, es);
  }
  void setItem(unsigned index, HTMLOptionElement* option, ExceptionState& es) {
    if (select_) select_->setItem(index, option, es);
  }
  void remove(int index) {
    if (select_) select_->remove(index);
  }
  void add(const HTMLSelectElement::AddElement& element, const HTMLSelectElement::AddBefore& before, ExceptionState& es) {
    if (select_) select_->add(element, before, es);
  }
  int selectedIndex() { return select_ ? select_->selectedIndex() : -1; }
  void setSelectedIndex(int v) {
    if (select_) select_->setSelectedIndex(v);
  }
  const ScriptWrappable* wrapperOwner() const override { return select_; }

 private:
  HTMLSelectElement* select_;
};

}  // namespace web::html
