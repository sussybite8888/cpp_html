#include "html/elements/forms/html_controls.h"

#include <cmath>

#include "base/string_utils.h"
#include "dom/events/more_events.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "html/forms/form_support.h"
#include "html/forms/form_ua_shadow.h"

namespace web::html {

using namespace forms;
using dom::ElementTraversal::firstWithin;
using dom::ElementTraversal::next;

namespace {
CommandHandler g_commandHandler = nullptr;

std::optional<double> parseNumberAttr(const dom::Element& e, const AtomicString& name) {
  const AtomicString& v = attrOf(e, name);
  return v.isNull() ? std::nullopt : parseValidFloat(v.string());
}
void setNumberAttr(dom::Element& e, const AtomicString& name, double v) { setAttr(e, name, floatToString(v)); }
}  // namespace

void setCommandHandler(CommandHandler handler) { g_commandHandler = handler; }

// --- HTMLButtonElement -----------------------------------------------------------------------------------------------

String HTMLButtonElement::type() const {
  const char* k = matchKeyword(attrOf(*this, attr_names::kType), {"submit", "reset", "button"});
  return k ? k : "submit";
}
void HTMLButtonElement::setType(const String& v) { setAttr(*this, attr_names::kType, v); }

String HTMLButtonElement::command() const {
  const AtomicString& v = attrOf(*this, attr_names::kCommand);
  if (const char* k = matchKeyword(v, {"toggle-popover", "show-popover", "hide-popover", "close", "request-close", "show-modal"})) return k;
  return v.string().startsWith(u"--") ? v.string() : String::emptyString();
}
void HTMLButtonElement::setCommand(const String& v) { setAttr(*this, attr_names::kCommand, v); }

String HTMLButtonElement::popoverTargetAction() const {
  const char* k = matchKeyword(attrOf(*this, attr_names::kPopovertargetaction), {"toggle", "show", "hide"});
  return k ? k : "toggle";
}
void HTMLButtonElement::setPopoverTargetAction(const String& v) { setAttr(*this, attr_names::kPopovertargetaction, v); }

dom::Element* HTMLButtonElement::commandForElement() const {
  const AtomicString& id = attrOf(*this, attr_names::kCommandfor);
  if (id.isNull() || !isConnected()) return nullptr;
  return treeScope().getElementById(id);
}

String HTMLButtonElement::formAction() const {
  const AtomicString& v = attrOf(*this, attr_names::kFormaction);
  if (v.isEmpty()) return document().url().toString();
  url::URL u = url::URL::parse(stripLeadingAndTrailingWhitespace(v.string()).view(), &document().baseURL());
  return u.isValid() ? u.toString() : v.string();
}
void HTMLButtonElement::setFormAction(const String& v) { setAttr(*this, attr_names::kFormaction, v); }
String HTMLButtonElement::formEnctype() const {
  const AtomicString& a = attrOf(*this, attr_names::kFormenctype);
  if (a.isNull()) return String::emptyString();
  const char* k = matchKeyword(a, {"application/x-www-form-urlencoded", "multipart/form-data", "text/plain"});
  return k ? k : "application/x-www-form-urlencoded";
}
void HTMLButtonElement::setFormEnctype(const String& v) { setAttr(*this, attr_names::kFormenctype, v); }
String HTMLButtonElement::formMethod() const {
  const AtomicString& a = attrOf(*this, attr_names::kFormmethod);
  if (a.isNull()) return String::emptyString();
  const char* k = matchKeyword(a, {"get", "post", "dialog"});
  return k ? k : "get";
}
void HTMLButtonElement::setFormMethod(const String& v) { setAttr(*this, attr_names::kFormmethod, v); }

void HTMLButtonElement::appendEntries(std::vector<FormDataEntry>& out, const dom::Element* submitter, const String&) const {
  String name = nameAttribute();
  if (submitter != this || name.isEmpty()) return;
  FormDataEntry e;
  e.name = name;
  e.value = attrString(*this, attr_names::kValue);
  out.push_back(std::move(e));
}

bool HTMLButtonElement::isBarredFromConstraintValidation() const {
  return type() != "submit" || HTMLFormControlElement::isBarredFromConstraintValidation();
}

bool HTMLButtonElement::matchesDefaultPseudo() const {
  HTMLFormElement* f = formOwner();
  return isSubmitButton() && f && f->defaultButton() == this;
}

void HTMLButtonElement::activationBehavior(dom::Event&) {
  RefPtr<HTMLButtonElement> keep(this);
  if (isActuallyDisabled()) return;
  String t = type();
  HTMLFormElement* f = formOwner();
  if (f && isConnected()) {
    if (t == "submit") return f->submitForm(this, false);
    if (t == "reset") return f->reset();
  }
  // §4.10.6: a button without a form action behavior invokes the element named by commandfor.
  if (t == "button" || !f) {
    dom::Element* target = commandForElement();
    if (!target) return;
    String command = this->command();
    if (command.isEmpty()) return;
    dom::CommandEvent::Init init;
    init.cancelable = true;
    init.source = this;
    init.command = command;
    RefPtr<dom::CommandEvent> event = dom::CommandEvent::create(AtomicString("command"), init);
    if (target->dispatchEvent(*event) && g_commandHandler) g_commandHandler(*target, command, *this);
  }
}

void HTMLButtonElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFormControlElement::attributeChanged(mod);
  if (mod.name.namespaceURI().isNull() && mod.name.localName() == attr_names::kType) {
    validityChanged();
    pseudoChanged(*this, dom::PseudoState::Default);
  }
}

// --- HTMLLabelElement ----------------------------------------------------------------------------------------------------

HTMLFormElement* HTMLLabelElement::form() const {
  dom::Element* c = labeledControlOf(const_cast<HTMLLabelElement&>(*this));
  ListedElement* l = c ? listedElementOf(*c) : nullptr;
  return l ? l->formOwner() : nullptr;
}

void HTMLLabelElement::activationBehavior(dom::Event& event) {
  // §4.10.4: a click on the label (not on interactive content inside it) activates the labeled control.
  auto* target = event.target() && event.target()->isNode() ? static_cast<dom::Node*>(event.target()) : nullptr;
  for (dom::Node* n = target; n && n != this; n = n->parentNode())
    if (n->isElementNode() && static_cast<dom::Element*>(n)->isInteractiveContent()) return;
  dom::Element* c = labeledControlOf(*this);
  if (!c || !c->isHTMLElement() || (target && c->contains(target))) return;
  if (ListedElement* l = listedElementOf(*c); l && l->isActuallyDisabled()) return;
  static_cast<HTMLElement*>(c)->click();
}

// --- HTMLOutputElement -----------------------------------------------------------------------------------------------

RefPtr<dom::DOMTokenList> HTMLOutputElement::htmlFor() {
  if (!htmlFor_) htmlFor_ = makeRef<dom::DOMTokenList>(*this, qa(attr_names::kFor));
  return htmlFor_;
}
String HTMLOutputElement::defaultValue() const { return defaultMode_ ? textContent() : defaultOverride_; }
void HTMLOutputElement::setDefaultValue(const String& v) {
  if (defaultMode_) {
    settingValue_ = true;
    IgnoredExceptionState es;
    setTextContent(v, es);
    settingValue_ = false;
  } else {
    defaultOverride_ = v;
  }
}
String HTMLOutputElement::value() const { return textContent(); }
void HTMLOutputElement::setValue(const String& v) {
  // §4.10.12: the first value assignment remembers the default value.
  if (defaultMode_) {
    defaultOverride_ = textContent();
    defaultMode_ = false;
  }
  settingValue_ = true;
  IgnoredExceptionState es;
  setTextContent(v, es);
  settingValue_ = false;
}
void HTMLOutputElement::resetControl() {
  if (defaultMode_) return;
  settingValue_ = true;
  IgnoredExceptionState es;
  setTextContent(defaultOverride_, es);
  settingValue_ = false;
  defaultMode_ = true;
}
void HTMLOutputElement::childrenChanged(const ChildrenChange& change) {
  HTMLFormControlElement::childrenChanged(change);
  (void)settingValue_;
}

// --- HTMLProgressElement -----------------------------------------------------------------------------------------------

double HTMLProgressElement::max() const {
  auto v = parseNumberAttr(*this, attr_names::kMax);
  return v && *v > 0 ? *v : 1.0;
}
bool HTMLProgressElement::hasValue() const { return parseNumberAttr(*this, attr_names::kValue).has_value(); }
double HTMLProgressElement::value() const {
  auto v = parseNumberAttr(*this, attr_names::kValue);
  if (!v) return 0;
  return std::min(std::max(*v, 0.0), max());
}
void HTMLProgressElement::setValue(double v) { setNumberAttr(*this, attr_names::kValue, v < 0 ? 0 : v); }
void HTMLProgressElement::setMax(double v, ExceptionState& es) {
  if (v <= 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The value provided (" + floatToString(v) + ") is not positive.");
  setNumberAttr(*this, attr_names::kMax, v);
}
double HTMLProgressElement::position() const { return hasValue() ? value() / max() : -1; }
RefPtr<dom::NodeList> HTMLProgressElement::labels() {
  if (!labels_) labels_ = makeLabelsList(*this);
  return labels_;
}
void HTMLProgressElement::ensureUserAgentShadowTree() { buildProgressShadow(*this, position() < 0 ? -1 : position() * 100); }
void HTMLProgressElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  if (mod.name.localName() == attr_names::kValue || mod.name.localName() == attr_names::kMax) {
    if (userAgentShadowRoot()) ensureUserAgentShadowTree();
    pseudoChanged(*this, dom::PseudoState::Indeterminate);
  }
}
void HTMLProgressElement::insertedInto(dom::ContainerNode& p) {
  HTMLElement::insertedInto(p);
  if (isConnected() && !userAgentShadowRoot()) ensureUserAgentShadowTree();
}

// --- HTMLMeterElement ------------------------------------------------------------------------------------------------------

double HTMLMeterElement::min() const { return parseNumberAttr(*this, attr_names::kMin).value_or(0.0); }
double HTMLMeterElement::max() const {
  double lo = min();
  return std::max(parseNumberAttr(*this, attr_names::kMax).value_or(std::max(1.0, lo)), lo);
}
double HTMLMeterElement::value() const { return std::min(std::max(parseNumberAttr(*this, attr_names::kValue).value_or(0.0), min()), max()); }
double HTMLMeterElement::low() const { return std::min(std::max(parseNumberAttr(*this, attr_names::kLow).value_or(min()), min()), max()); }
double HTMLMeterElement::high() const {
  return std::min(std::max(parseNumberAttr(*this, attr_names::kHigh).value_or(max()), low()), max());
}
double HTMLMeterElement::optimum() const {
  return std::min(std::max(parseNumberAttr(*this, attr_names::kOptimum).value_or((min() + max()) / 2), min()), max());
}
void HTMLMeterElement::setValue(double v) { setNumberAttr(*this, attr_names::kValue, v); }
void HTMLMeterElement::setMin(double v) { setNumberAttr(*this, attr_names::kMin, v); }
void HTMLMeterElement::setMax(double v) { setNumberAttr(*this, attr_names::kMax, v); }
void HTMLMeterElement::setLow(double v) { setNumberAttr(*this, attr_names::kLow, v); }
void HTMLMeterElement::setHigh(double v) { setNumberAttr(*this, attr_names::kHigh, v); }
void HTMLMeterElement::setOptimum(double v) { setNumberAttr(*this, attr_names::kOptimum, v); }
RefPtr<dom::NodeList> HTMLMeterElement::labels() {
  if (!labels_) labels_ = makeLabelsList(*this);
  return labels_;
}

const char* HTMLMeterElement::gaugeRegionPseudo() const {
  // §4.10.14: the optimum point decides which region is "good"; the value's region sets the bar's color.
  double v = value(), lo = low(), hi = high(), opt = optimum();
  const char* good = "-webkit-meter-optimum-value";
  const char* mid = "-webkit-meter-suboptimum-value";
  const char* bad = "-webkit-meter-even-less-good-value";
  if (opt < lo) return v < lo ? good : v <= hi ? mid : bad;
  if (opt > hi) return v > hi ? good : v >= lo ? mid : bad;
  return v >= lo && v <= hi ? good : mid;
}

void HTMLMeterElement::ensureUserAgentShadowTree() {
  double span = max() - min();
  buildMeterShadow(*this, span > 0 ? (value() - min()) / span * 100 : 0, gaugeRegionPseudo());
}
void HTMLMeterElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull() || !userAgentShadowRoot()) return;
  const AtomicString& n = mod.name.localName();
  if (n == attr_names::kValue || n == attr_names::kMin || n == attr_names::kMax || n == attr_names::kLow || n == attr_names::kHigh || n == attr_names::kOptimum)
    ensureUserAgentShadowTree();
}
void HTMLMeterElement::insertedInto(dom::ContainerNode& p) {
  HTMLElement::insertedInto(p);
  if (isConnected() && !userAgentShadowRoot()) ensureUserAgentShadowTree();
}

// --- HTMLFieldSetElement / HTMLLegendElement -----------------------------------------------------------------------

RefPtr<dom::HTMLCollection> HTMLFieldSetElement::elements() {
  if (!elements_) {
    elements_ = makeRef<dom::HTMLCollection>(*this, dom::CollectionType::Custom, [](const dom::Element& e) { return listedElementOf(const_cast<dom::Element&>(e)) != nullptr; });
    elements_->releaseRootKeepAlive();
  }
  return elements_;
}

bool HTMLFieldSetElement::matchesValidityPseudo(bool valid) const {
  // Selectors 4 :valid/:invalid on a fieldset reflect the controls it contains.
  bool allValid = true;
  for (dom::Element* e = firstWithin(*this); e; e = next(*e, this))
    if (ListedElement* l = listedElementOf(*e); l && !l->isBarredFromConstraintValidation() && l->validityBits() != 0) allValid = false;
  return allValid == valid;
}

void HTMLFieldSetElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFormControlElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull() || mod.name.localName() != attr_names::kDisabled) return;
  // A disabled fieldset disables its descendant controls: refresh their :disabled / :enabled / validity state.
  for (dom::Element* e = firstWithin(*this); e; e = next(*e, this))
    if (ListedElement* l = listedElementOf(*e)) {
      pseudoChanged(*e, dom::PseudoState::Disabled);
      pseudoChanged(*e, dom::PseudoState::Enabled);
      l->validityChanged();
    }
}

HTMLFormElement* HTMLLegendElement::form() const {
  const dom::Element* p = parentElement();
  if (!isHTMLTag(p, html_names::kFieldset)) return nullptr;
  return static_cast<const HTMLFieldSetElement*>(p)->formOwner();
}

}  // namespace web::html
