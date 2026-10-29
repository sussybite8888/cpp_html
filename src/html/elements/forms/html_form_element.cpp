#include "html/elements/forms/html_form_element.h"

#include <memory>
#include <unordered_map>

#include "dom/custom_elements.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "html/elements/forms/html_input_element.h"
#include "html/forms/form_submission.h"
#include "html/forms/form_support.h"

namespace web::html {

using namespace forms;
using dom::ElementTraversal::firstWithin;
using dom::ElementTraversal::next;

namespace {

// --- per-document FormSubmitHost registry (the FrameOwnerHost pattern) ------------------------------------------------
class HostEntry final : public dom::ContextDestroyedObserver {
 public:
  HostEntry(dom::Document& d, FormSubmitHost* h) : document(&d), host(h) {}
  void contextDestroyed(dom::ExecutionContext&) override;
  dom::Document* document;
  FormSubmitHost* host;
};
std::unordered_map<const dom::Document*, std::unique_ptr<HostEntry>>& hosts() {
  static auto* map = new std::unordered_map<const dom::Document*, std::unique_ptr<HostEntry>>();
  return *map;
}
void HostEntry::contextDestroyed(dom::ExecutionContext&) { hosts().erase(document); }

DialogCloser g_dialogCloser = nullptr;
FormDataBridge g_bridge;

dom::ContainerNode& treeRootOf(const dom::Node& n) {
  dom::Node* root = n.treeRoot();
  return static_cast<dom::ContainerNode&>(*root);
}

bool isLabelableElement(dom::Element& e) { return e.isLabelable() || (listedElementOf(e) != nullptr && !isBuiltInControl(e)); }

}  // namespace

void setFormSubmitHost(dom::Document& document, FormSubmitHost* host) {
  auto& map = hosts();
  auto it = map.find(&document);
  if (it != map.end()) {
    document.removeContextDestroyedObserver(it->second.get());
    map.erase(it);
  }
  if (!host || document.isContextDestroyed()) return;
  auto entry = std::make_unique<HostEntry>(document, host);
  document.addContextDestroyedObserver(entry.get());
  map.emplace(&document, std::move(entry));
}
FormSubmitHost* formSubmitHost(const dom::Document& document) {
  auto it = hosts().find(&document);
  return it == hosts().end() ? nullptr : it->second->host;
}
void setDialogCloser(DialogCloser closer) { g_dialogCloser = closer; }
DialogCloser dialogCloser() { return g_dialogCloser; }
void setFormDataBridge(const FormDataBridge& bridge) { g_bridge = bridge; }
const FormDataBridge& formDataBridge() { return g_bridge; }

HTMLFormElement* formOwnerOfElement(dom::Element& e) {
  ListedElement* l = listedElementOf(e);
  return l ? l->formOwner() : nullptr;
}
RefPtr<ValidityState> validityOfElement(dom::Element& e) {
  ListedElement* l = listedElementOf(e);
  return l ? l->validityState() : nullptr;
}

// --- labels -----------------------------------------------------------------------------------------------------------

dom::Element* labeledControlOf(dom::Element& label) {
  // §4.10.4: the `for` attribute names the first element in the tree with that ID; without it, the first labelable
  // descendant in tree order.
  const AtomicString& id = attrOf(label, attr_names::kFor);
  if (!id.isNull()) {
    dom::Element* target = label.treeScope().getElementById(id);
    return target && isLabelableElement(*target) ? target : nullptr;
  }
  for (dom::Element* e = firstWithin(label); e; e = next(*e, &label))
    if (isLabelableElement(*e)) return e;
  return nullptr;
}

namespace {
// The labels of a control: every label element in its tree whose labeled control is the control (live).
class LabelsNodeList final : public dom::NodeList {
  DEFINE_WRAPPERTYPEINFO_AS(NodeList);

 public:
  explicit LabelsNodeList(dom::Element& control) : control_(&control) {}
  unsigned length() const override {
    refresh();
    return static_cast<unsigned>(cache_.size());
  }
  dom::Node* item(unsigned i) const override {
    refresh();
    return i < cache_.size() ? cache_[i] : nullptr;
  }
  bool isLive() const override { return true; }
  const ScriptWrappable* wrapperOwner() const override { return control_; }

 private:
  void refresh() const {
    uint64_t version = control_->document().domTreeVersion();
    if (version == version_) return;
    version_ = version;
    cache_.clear();
    dom::ContainerNode& root = treeRootOf(*control_);
    for (dom::Element* e = firstWithin(root); e; e = next(*e, &root))
      if (isHTMLTag(e, html_names::kLabel) && labeledControlOf(*e) == control_) cache_.push_back(e);
  }
  dom::Element* control_;
  mutable uint64_t version_ = ~0ull;
  mutable std::vector<dom::Element*> cache_;
};
}  // namespace

RefPtr<dom::NodeList> makeLabelsList(dom::Element& control) { return makeRef<LabelsNodeList>(control); }

// --- HTMLFormControlElement ---------------------------------------------------------------------------------------

HTMLFormControlElement::~HTMLFormControlElement() = default;

RefPtr<dom::NodeList> HTMLFormControlElement::labels() {
  if (!labels_) labels_ = makeLabelsList(*this);
  return labels_;
}
String HTMLFormControlElement::nameAttribute() const { return attrString(*this, attr_names::kName); }
bool HTMLFormControlElement::supportsFocus() const {
  // Buttons, inputs, selects and textareas are focusable by default (HTML §6.6.3); fieldset and output only with a tabindex.
  return !isActuallyDisabled() && (isFocusableByDefault() || HTMLElement::supportsFocus());
}

bool HTMLFormControlElement::matchesValidityPseudo(bool valid) const {
  auto* self = const_cast<HTMLFormControlElement*>(this);
  return !self->isBarredFromConstraintValidation() && (self->validityBits() == 0) == valid;
}

void HTMLFormControlElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  ancestorChainChanged(true);
  if (isConnected()) ensureUserAgentShadowTree();
}
void HTMLFormControlElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  ancestorChainChanged(false);
}
void HTMLFormControlElement::didMoveToNewDocument(dom::Document& oldDocument) {
  HTMLElement::didMoveToNewDocument(oldDocument);
  formOwnerChanged();
}
void HTMLFormControlElement::formOwnerChanged() {}

void HTMLFormControlElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == attr_names::kForm) {
    setParserFormOwner(nullptr);  // script changed the association: the parser's form element pointer no longer applies
    ancestorChainChanged(true);
  } else if (n == attr_names::kDisabled) {
    pseudoChanged(*this, dom::PseudoState::Disabled);
    pseudoChanged(*this, dom::PseudoState::Enabled);
    validityChanged();
  } else if (n == attr_names::kRequired) {
    pseudoChanged(*this, dom::PseudoState::Required);
    pseudoChanged(*this, dom::PseudoState::Optional);
    validityChanged();
  } else if (n == attr_names::kReadonly) {
    pseudoChanged(*this, dom::PseudoState::ReadOnly);
    pseudoChanged(*this, dom::PseudoState::ReadWrite);
    validityChanged();
  }
}

// --- HTMLFormControlsCollection ---------------------------------------------------------------------------------------

HTMLFormControlsCollection::HTMLFormControlsCollection(HTMLFormElement& form)
    : HTMLCollection(treeRootOf(form), dom::CollectionType::FormControls,
                     [weak = form.weakPtr()](const dom::Element& e) {
                       HTMLFormElement* f = weak.get();
                       if (!f) return false;
                       ListedElement* l = listedElementOf(const_cast<dom::Element&>(e));
                       if (!l || l->formOwner() != f) return false;
                       if (isHTMLTag(&e, html_names::kInput) && static_cast<const HTMLInputElement&>(e).type() == "image") return false;
                       return true;
                     }),
      form_(&form) {
  releaseRootKeepAlive();
}

void HTMLFormControlsCollection::retarget(dom::ContainerNode& root) {
  root_ = &root;
  cachedVersion_ = ~0ull;
}

const ScriptWrappable* HTMLFormControlsCollection::wrapperOwner() const { return form_; }

HTMLFormControlsCollection::NamedResult HTMLFormControlsCollection::namedItem(const AtomicString& name) const {
  if (name.isEmpty() || !form_) return std::nullopt;
  std::vector<dom::Element*> matches;
  for (dom::Element* e : elements())
    if (e->idAttribute() == name || attrOf(*e, attr_names::kName) == name) matches.push_back(e);
  if (matches.empty()) return std::nullopt;
  if (matches.size() == 1) return std::variant<RefPtr<RadioNodeList>, RefPtr<dom::Element>>(RefPtr<dom::Element>(matches[0]));
  return std::variant<RefPtr<RadioNodeList>, RefPtr<dom::Element>>(makeRef<RadioNodeList>(*form_, name, form_));
}

// --- RadioNodeList ---------------------------------------------------------------------------------------------------

std::vector<dom::Element*> RadioNodeList::collect() const {
  std::vector<dom::Element*> out;
  if (!form_) return out;
  dom::ContainerNode& root = treeRootOf(*form_);
  for (dom::Element* e = firstWithin(root); e; e = next(*e, &root)) {
    bool member = false;
    if (ListedElement* l = listedElementOf(*e)) {
      member = l->formOwner() == form_ && !(isHTMLTag(e, html_names::kInput) && static_cast<HTMLInputElement*>(e)->type() == "image");
    } else if (isHTMLTag(e, html_names::kImg)) {
      member = nearestFormAncestor(*e) == form_;
    }
    if (member && (e->idAttribute() == name_ || attrOf(*e, attr_names::kName) == name_)) out.push_back(e);
  }
  return out;
}
unsigned RadioNodeList::length() const { return static_cast<unsigned>(collect().size()); }
dom::Node* RadioNodeList::item(unsigned i) const {
  auto all = collect();
  return i < all.size() ? all[i] : nullptr;
}
String RadioNodeList::value() const {
  for (dom::Element* e : collect())
    if (isHTMLTag(e, html_names::kInput)) {
      auto* in = static_cast<HTMLInputElement*>(e);
      if (in->type() == "radio" && in->checked()) return in->value();
    }
  return String::emptyString();
}
void RadioNodeList::setValue(const String& v) {
  for (dom::Element* e : collect())
    if (isHTMLTag(e, html_names::kInput)) {
      auto* in = static_cast<HTMLInputElement*>(e);
      if (in->type() == "radio" && in->value() == v) {
        in->setChecked(true);
        return;
      }
    }
}

// --- HTMLFormElement ---------------------------------------------------------------------------------------------------

HTMLFormElement::HTMLFormElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
HTMLFormElement::~HTMLFormElement() {
  if (elements_) elements_->formDestroyed();
}

String HTMLFormElement::action() const { return actionURLReflection(*this, attr_names::kAction); }
void HTMLFormElement::setAction(const String& v) { setAttr(*this, attr_names::kAction, v); }
String HTMLFormElement::autocomplete() const { return attrOf(*this, attr_names::kAutocomplete).equalsIgnoringASCIICase(u"off") ? "off" : "on"; }
void HTMLFormElement::setAutocomplete(const String& v) { setAttr(*this, attr_names::kAutocomplete, v); }
String HTMLFormElement::enctype() const {
  const char* k = matchKeyword(attrOf(*this, attr_names::kEnctype), {"application/x-www-form-urlencoded", "multipart/form-data", "text/plain"});
  return k ? k : "application/x-www-form-urlencoded";
}
void HTMLFormElement::setEnctype(const String& v) { setAttr(*this, attr_names::kEnctype, v); }
String HTMLFormElement::method() const {
  const char* k = matchKeyword(attrOf(*this, attr_names::kMethod), {"get", "post", "dialog"});
  return k ? k : "get";
}
void HTMLFormElement::setMethod(const String& v) { setAttr(*this, attr_names::kMethod, v); }

RefPtr<dom::DOMTokenList> HTMLFormElement::relList() {
  if (!relList_)
    relList_ = makeRef<dom::DOMTokenList>(*this, qa(attr_names::kRel), [](const String& t) {
      return t.equalsIgnoringASCIICase(u"noopener") || t.equalsIgnoringASCIICase(u"noreferrer") || t.equalsIgnoringASCIICase(u"opener");
    });
  return relList_;
}

RefPtr<HTMLFormControlsCollection> HTMLFormElement::elements() {
  if (!elements_) elements_ = makeRef<HTMLFormControlsCollection>(*this);
  return elements_;
}

std::vector<HTMLFormControlElement*> HTMLFormElement::controls() const {
  std::vector<HTMLFormControlElement*> out;
  dom::ContainerNode& root = treeRootOf(*this);
  for (dom::Element* e = firstWithin(root); e; e = next(*e, &root)) {
    ListedElement* l = listedElementOf(*e);
    if (l && l->formOwner() == this && isBuiltInControl(*e)) out.push_back(static_cast<HTMLFormControlElement*>(static_cast<HTMLElement*>(e)));
  }
  return out;
}

unsigned HTMLFormElement::length() { return elements()->length(); }
dom::Element* HTMLFormElement::item(unsigned index) { return elements()->item(index); }

std::optional<std::variant<RefPtr<RadioNodeList>, RefPtr<dom::Element>>> HTMLFormElement::namedItem(const AtomicString& name) {
  if (name.isEmpty()) return std::nullopt;
  RadioNodeList list(*this, name, this);
  unsigned n = list.length();
  if (n == 0) return std::nullopt;
  if (n == 1) return std::variant<RefPtr<RadioNodeList>, RefPtr<dom::Element>>(RefPtr<dom::Element>(static_cast<dom::Element*>(list.item(0))));
  return std::variant<RefPtr<RadioNodeList>, RefPtr<dom::Element>>(makeRef<RadioNodeList>(*this, name, this));
}

std::vector<String> HTMLFormElement::supportedPropertyNames() {
  std::vector<String> names;
  auto add = [&](const AtomicString& s) {
    if (s.isEmpty()) return;
    for (const String& have : names)
      if (have == s.string()) return;
    names.push_back(s.string());
  };
  dom::ContainerNode& root = treeRootOf(*this);
  for (dom::Element* e = firstWithin(root); e; e = next(*e, &root)) {
    ListedElement* l = listedElementOf(*e);
    bool member = l ? l->formOwner() == this && !(isHTMLTag(e, html_names::kInput) && static_cast<HTMLInputElement*>(e)->type() == "image")
                    : isHTMLTag(e, html_names::kImg) && nearestFormAncestor(*e) == this;
    if (!member) continue;
    add(e->idAttribute());
    add(attrOf(*e, attr_names::kName));
  }
  return names;
}

void HTMLFormElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  retargetElements();
}
void HTMLFormElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  retargetElements();
}
void HTMLFormElement::retargetElements() {
  if (elements_) elements_->retarget(treeRootOf(*this));
}

bool HTMLFormElement::checkValidity() {
  // §4.10.21.3 "statically validate the constraints": first collect every candidate that fails its constraints (no
  // script runs during the walk), then fire a cancelable `invalid` event at each one.
  RefPtr<HTMLFormElement> keep(this);
  std::vector<RefPtr<dom::Element>> invalid;
  dom::ContainerNode& root = treeRootOf(*this);
  for (dom::Element* e = firstWithin(root); e; e = next(*e, &root)) {
    ListedElement* l = listedElementOf(*e);
    if (l && l->formOwner() == this && !l->isBarredFromConstraintValidation() && l->validityBits() != 0) invalid.push_back(e);
  }
  for (auto& e : invalid) fireEvent(*e, "invalid", false, true);
  return invalid.empty();
}

bool HTMLFormElement::interactivelyValidate() {
  std::vector<RefPtr<dom::Element>> invalid, unhandled;
  dom::ContainerNode& root = treeRootOf(*this);
  for (dom::Element* e = firstWithin(root); e; e = next(*e, &root)) {
    ListedElement* l = listedElementOf(*e);
    if (!l || l->formOwner() != this) continue;
    l->setUserInteracted();  // the user attempted to submit: :user-invalid may match now
    if (!l->isBarredFromConstraintValidation() && l->validityBits() != 0) invalid.push_back(e);
  }
  if (invalid.empty()) return true;
  for (auto& e : invalid)
    if (fireEvent(*e, "invalid", false, true)) unhandled.push_back(e);
  if (!unhandled.empty() && unhandled[0]->isConnected() && unhandled[0]->isFocusable()) {
    if (dom::DocumentHost* h = document().host()) h->requestFocusChange(unhandled[0].get());
    else document().setFocusedElement(unhandled[0]);
  }
  return false;
}

bool HTMLFormElement::reportValidity() {
  RefPtr<HTMLFormElement> keep(this);
  return interactivelyValidate();
}

void HTMLFormElement::reset() {
  // §4.10.18.7 "reset": the reset event is cancelable; when not canceled every resettable element resets.
  RefPtr<HTMLFormElement> keep(this);
  if (!fireEvent(*this, "reset", true, true)) return;
  dom::ContainerNode& root = treeRootOf(*this);
  for (dom::Element* e = firstWithin(root); e; e = next(*e, &root)) {
    ListedElement* l = listedElementOf(*e);
    if (!l || l->formOwner() != this) continue;
    if (isBuiltInControl(*e)) {
      auto* c = static_cast<HTMLFormControlElement*>(static_cast<HTMLElement*>(e));
      if (c->isResettable()) c->resetControl();
    } else {
      dom::CustomElementReactionQueue::enqueueCallbackReaction(*e, "formResetCallback", std::vector<String>{});
    }
  }
}

void HTMLFormElement::submit(ExceptionState& es) {
  if (constructingEntryList_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The form is constructing its entry list.");
    return;
  }
  submitForm(nullptr, true);
}

void HTMLFormElement::requestSubmit(dom::Element* submitter, ExceptionState& es) {
  if (submitter) {
    auto* control = submitter->isHTMLElement() && static_cast<HTMLElement*>(submitter)->isFormControlElement()
                        ? static_cast<HTMLFormControlElement*>(static_cast<HTMLElement*>(submitter))
                        : nullptr;
    if (!control || !control->isSubmitButton()) {
      es.throwTypeError("The specified element is not a submit button.");
      return;
    }
    if (control->formOwner() != this) {
      es.throwDOMException(DOMExceptionCode::NotFoundError, "The specified element is not owned by this form element.");
      return;
    }
  }
  submitForm(submitter, false);
}

HTMLFormControlElement* HTMLFormElement::defaultButton() const {
  for (HTMLFormControlElement* c : controls())
    if (c->isSubmitButton()) return c;
  return nullptr;
}

void HTMLFormElement::implicitSubmission(dom::Element& control) {
  // §4.10.21.2 implicit submission.
  if (HTMLFormControlElement* button = defaultButton()) {
    if (!button->isActuallyDisabled()) static_cast<HTMLElement*>(button)->click();
    return;
  }
  int blocking = 0;
  for (HTMLFormControlElement* c : controls()) {
    if (!isHTMLTag(c, html_names::kInput)) continue;
    InputType t = inputTypeFromAttribute(static_cast<HTMLInputElement*>(c)->type());
    if (isTextInputType(t) || isDateTimeType(t) || t == InputType::Number) ++blocking;
  }
  if (blocking <= 1) submitForm(nullptr, false);
}

void HTMLFormElement::submitForm(dom::Element* submitter, bool fromSubmitMethod) {
  RefPtr<HTMLFormElement> keep(this);
  if (!canNavigate() || constructingEntryList_) return;
  if (!fromSubmitMethod) {
    if (firingSubmissionEvents_) return;
    firingSubmissionEvents_ = true;
    bool novalidate = hasAttr(*this, attr_names::kNovalidate) || (submitter && hasAttr(*submitter, attr_names::kFormnovalidate));
    bool ok = novalidate || interactivelyValidate();
    if (ok) {
      dom::SubmitEvent::Init init;
      init.bubbles = init.cancelable = true;
      init.submitter = submitter;
      RefPtr<dom::SubmitEvent> event = dom::SubmitEvent::create(AtomicString("submit"), init);
      ok = dispatchEvent(*event);
    }
    firingSubmissionEvents_ = false;
    if (!ok || !canNavigate()) return;
  }
  String charset = encoding::encodingName(forms::submissionEncoding(*this));
  ExceptionState es;
  std::optional<std::vector<FormDataEntry>> entries = constructEntryList(*this, submitter, es, charset);
  if (!entries || !canNavigate()) return;  // §4.10.21.3: a formdata listener may have disconnected the form
  std::optional<FormSubmission> submission = planSubmission(submitter, *entries);
  if (!submission) return;
  if (submission->method == FormSubmission::Method::Dialog) {
    // §4.10.21.3 step "dialog": close the nearest dialog ancestor with the submitter's value as the result.
    for (dom::Element* p = parentElement(); p; p = p->parentElement())
      if (isHTMLTag(p, AtomicString("dialog"))) {
        if (g_dialogCloser) g_dialogCloser(*p, submission->dialogResult);
        return;
      }
    return;
  }
  if (FormSubmitHost* host = formSubmitHost(document())) host->submitForm(document(), std::move(*submission));
  else if (dom::DocumentHost* h = document().host(); h && submission->method == FormSubmission::Method::Get)
    h->navigate(submission->action, submission->target, submission->replace);
}

}  // namespace web::html
