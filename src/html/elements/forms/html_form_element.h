// HTMLFormElement (HTML §4.10.3), the form controls collection and RadioNodeList (§2.7.4 / §4.10.3), and the
// HTMLFormControlElement base shared by button, fieldset, input, output, select and textarea (listed elements).
// Owner: html-forms-dom.
#pragma once

#include <variant>

#include "dom/collections.h"
#include "html/elements/html_element.h"
#include "html/forms/entry_list.h"
#include "html/forms/listed_element.h"

namespace web::html {

class HTMLFormElement;
class RadioNodeList;

// Base of the built-in listed elements. Concrete classes add DEFINE_WRAPPERTYPEINFO().
class HTMLFormControlElement : public HTMLElement, public ListedElement {
 public:
  HTMLFormControlElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name), ListedElement(static_cast<dom::Element&>(*this)) {}
  ~HTMLFormControlElement() override;

  // IDL shared by the controls.
  HTMLFormElement* form() const { return formOwner(); }
  RefPtr<ValidityState> validity() { return validityState(); }
  RefPtr<dom::NodeList> labels();

  // Form submission and reset (§4.10.21.4, §4.10.18.7) overridden by the controls.
  virtual bool isSubmittable() const { return false; }  // button input select textarea
  virtual bool isResettable() const { return false; }   // input output select textarea
  virtual bool isSubmitButton() const { return false; }
  virtual bool isButtonForForm() const { return false; }
  // Appends this control's entries (§4.10.21.4 step 5.x); `submitter` is the submit button in use, if any.
  virtual void appendEntries(std::vector<FormDataEntry>& out, const dom::Element* submitter, const String& encoding) const {}
  virtual void resetControl() {}
  // The `name` content attribute ("" when absent).
  String nameAttribute() const;

  // dom::Element / HTMLElement
  bool isFormControlElement() const override { return true; }
  bool isFormControl() const override { return true; }
  bool isDisabledFormControl() const override { return isActuallyDisabled(); }
  bool supportsFocus() const override;
  virtual bool isFocusableByDefault() const { return true; }
  bool isLabelable() const override { return true; }
  bool isInteractiveContent() const override { return true; }
  bool matchesValidityPseudo(bool valid) const override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  void didMoveToNewDocument(dom::Document& oldDocument) override;
  // The UA shadow tree (placeholder, inner editor, spin buttons, ...), built on first use and rebuilt by the
  // control when its type changes. Idempotent.
  virtual void ensureUserAgentShadowTree() {}

 protected:
  // Called after the `form` attribute or the ancestor chain changed.
  void formOwnerChanged() override;
  RefPtr<dom::NodeList> labels_;
};

// form.elements (§4.10.3): the listed elements whose form owner is the form, except input type=image. It is an
// HTMLCollection rooted at the form's tree root (form= can associate controls outside the form's subtree) whose
// filter asks the elements for their current form owner.
class HTMLFormControlsCollection final : public dom::HTMLCollection {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using NamedResult = std::optional<std::variant<RefPtr<RadioNodeList>, RefPtr<dom::Element>>>;
  explicit HTMLFormControlsCollection(HTMLFormElement& form);
  void formDestroyed() { form_ = nullptr; }
  // The tree root changed (the form was inserted or removed).
  void retarget(dom::ContainerNode& root);
  NamedResult namedItem(const AtomicString& name) const;
  const ScriptWrappable* wrapperOwner() const override;

 private:
  HTMLFormElement* form_;
};

// RadioNodeList (§2.7.4 / §4.10.3): the live set of form controls and images with an id or name, with a value that
// reads and writes the checked radio button.
class RadioNodeList final : public dom::NodeList {
  DEFINE_WRAPPERTYPEINFO();

 public:
  RadioNodeList(dom::Element& owner, const AtomicString& name, HTMLFormElement* form) : owner_(&owner), name_(name), form_(form) {}
  unsigned length() const override;
  dom::Node* item(unsigned index) const override;
  bool isLive() const override { return true; }
  String value() const;
  void setValue(const String& v);
  const ScriptWrappable* wrapperOwner() const override { return owner_; }

 private:
  std::vector<dom::Element*> collect() const;
  dom::Element* owner_;
  AtomicString name_;
  HTMLFormElement* form_;  // null: a fieldset-free list rooted at the owner's tree
};

class HTMLFormElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLFormElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLFormElement() override;

  // --- IDL ----------------------------------------------------------------------------------------------------------
  String action() const;  // [ReflectSetter USVString]: the document URL when empty
  void setAction(const String& v);
  String autocomplete() const;  // "on" | "off"
  void setAutocomplete(const String& v);
  String enctype() const;  // limited to the three encodings
  void setEnctype(const String& v);
  String encoding() const { return enctype(); }
  void setEncoding(const String& v) { setEnctype(v); }
  String method() const;  // "get" | "post" | "dialog"
  void setMethod(const String& v);
  RefPtr<dom::DOMTokenList> relList();
  RefPtr<HTMLFormControlsCollection> elements();
  unsigned length();
  dom::Element* item(unsigned index);
  std::optional<std::variant<RefPtr<RadioNodeList>, RefPtr<dom::Element>>> namedItem(const AtomicString& name);
  std::vector<String> supportedPropertyNames();
  void submit(ExceptionState& es);
  void requestSubmit(dom::Element* submitter, ExceptionState& es);
  void reset();
  bool checkValidity();
  bool reportValidity();

  // --- engine API -------------------------------------------------------------------------------------------------
  // The listed elements whose form owner is this form, in tree order (all of them; image inputs included).
  std::vector<HTMLFormControlElement*> controls() const;
  // §4.10.21.3 "submit": `submitter` null = the form itself. Honors novalidate and fires the submit event unless
  // `fromSubmitMethod`.
  void submitForm(dom::Element* submitter, bool fromSubmitMethod);
  // §4.10.21.2 implicit submission: the control that received Enter. Clicks the default button, or submits when the
  // form has at most one field that blocks implicit submission.
  void implicitSubmission(dom::Element& control);
  // §4.10.21.2 the default button: the first submit button in tree order.
  HTMLFormControlElement* defaultButton() const;
  // §4.10.21.3 the submission for `submitter` without validation or events (used by tests and browser).
  std::optional<FormSubmission> planSubmission(dom::Element* submitter, const std::vector<FormDataEntry>& entries) const;
  // Interactive validation (§4.10.21.3 step "interactively validate"): fires invalid events; true when valid.
  bool interactivelyValidate();
  bool constructingEntryList() const { return constructingEntryList_; }
  void setConstructingEntryList(bool v) { constructingEntryList_ = v; }
  WeakPtr<HTMLFormElement> weakPtr() { return weak_.getWeakPtr(); }

  // dom::Element / HTMLElement
  bool isFormElement() const override { return true; }
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  bool isInteractiveContent() const override { return false; }

 private:
  bool canNavigate() const { return isConnected(); }
  void retargetElements();
  RefPtr<HTMLFormControlsCollection> elements_;
  RefPtr<dom::DOMTokenList> relList_;
  WeakPtrFactory<HTMLFormElement> weak_{this};
  bool constructingEntryList_ = false;
  bool firingSubmissionEvents_ = false;
};

// §4.10.4: the labeled control of a label element, and the live NodeList of a control's labels.
dom::Element* labeledControlOf(dom::Element& label);
RefPtr<dom::NodeList> makeLabelsList(dom::Element& control);

// The form owner of a form-associated element that is not a listed control (img): the nearest form ancestor.
HTMLFormElement* nearestFormAncestor(const dom::Element& e);
// The form owner of any listed element (built-in controls, object, form-associated custom elements); null for other elements.
// html_embedded.json can bind HTMLObjectElement.form to this.
HTMLFormElement* formOwnerOfElement(dom::Element& e);
// The ValidityState of any listed element; for <object> (always barred from validation) every flag is false.
// html_embedded.json can bind HTMLObjectElement.validity to this.
RefPtr<ValidityState> validityOfElement(dom::Element& e);

// --- hooks installed by the packages above html ----------------------------------------------------------------
// §4.10.21.3 "plan to navigate": the browser's frame loader receives the finished submission. The form's planned
// navigation is the host's to keep: it must replace a still-pending submission from the same form (same document, same
// task) with the newer one, as the spec's "planned navigation" slot does.
class FormSubmitHost {
 public:
  virtual ~FormSubmitHost() = default;
  virtual void submitForm(dom::Document& document, FormSubmission submission) = 0;
};
void setFormSubmitHost(dom::Document& document, FormSubmitHost* host);
FormSubmitHost* formSubmitHost(const dom::Document& document);

// method=dialog closes the nearest <dialog> ancestor with the submitter's value (html-interactive-scripting).
using DialogCloser = void (*)(dom::Element& dialog, const String& result);
void setDialogCloser(DialogCloser closer);
DialogCloser dialogCloser();

// FormData bridge (webapi owns FormData, which html cannot link): `create` makes a FormData object holding `entries`;
// `read` reads its entries back after the `formdata` event listeners ran.
struct FormDataBridge {
  WrappableRef (*create)(const std::vector<FormDataEntry>& entries) = nullptr;
  std::vector<FormDataEntry> (*read)(ScriptWrappable& formData) = nullptr;
};
void setFormDataBridge(const FormDataBridge& bridge);
const FormDataBridge& formDataBridge();

}  // namespace web::html
