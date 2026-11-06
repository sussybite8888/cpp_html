// Element class registration: HTML §4.10 forms (form label input button select datalist optgroup option textarea output
// progress meter fieldset legend), the parser hooks that associate controls with the form element pointer and clone the
// selected option into <selectedcontent>, and the form owner resolver for event handler scopes.
#include "html/elements/forms/form_associated_custom.h"
#include "html/elements/forms/html_controls.h"
#include "html/elements/forms/html_form_element.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "html/elements/forms/html_textarea_element.h"
#include "html/elements/html_element.h"
#include "html/elements/interactive/html_dialog_element.h"
#include "html/elements/interactive/invokers.h"
#include "html/forms/form_support.h"
#include "html/parser/parser_hooks.h"
#include "js/script/script_host.h"

namespace web::html {

namespace {

// HTML §13.2.6.1 "create an element for a token" step 15: a form-associated element created while the parser's form
// element pointer is set (and the element has no form attribute and is not inside a template) joins that form.
void controlHook(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo& info) {
  if (event != ParserElementEvent::Created || !info.formElementPointer || info.fragmentParsing) return;
  ListedElement* listed = listedElementOf(element);
  if (!listed || forms::hasAttr(element, attr_names::kForm)) return;
  if (info.formElementPointer->isHTMLElement() && static_cast<HTMLElement*>(info.formElementPointer)->isFormElement())
    listed->setParserFormOwner(static_cast<HTMLFormElement*>(info.formElementPointer));
}

// The element popping steps of option and select (customizable select: "maybe clone an option into selectedcontent").
void optionHook(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo&) {
  if (event != ParserElementEvent::Popped) return;
  if (auto* option = static_cast<HTMLOptionElement*>(static_cast<HTMLElement*>(&element)); forms::isHTMLTag(&element, html_names::kOption))
    if (HTMLSelectElement* s = option->ownerSelect()) s->updateSelectedContent();
}
void selectHook(dom::Element& element, ParserElementEvent event, const ParserElementEventInfo&) {
  if (event != ParserElementEvent::Popped || !forms::isHTMLTag(&element, html_names::kSelect)) return;
  auto* select = static_cast<HTMLSelectElement*>(static_cast<HTMLElement*>(&element));
  select->optionsChanged();
  select->updateSelectedContent();
}

// js::FormOwnerResolver: the form owner for an event handler's scope chain (HTML §8.1.8.1).
dom::Element* resolveFormOwner(dom::Element& e) {
  if (ListedElement* l = listedElementOf(e)) return l->formOwner();
  if (forms::isHTMLTag(&e, html_names::kImg)) return nearestFormAncestor(e);
  return nullptr;
}

}  // namespace

void registerFormElements(ElementClassRegistry& registry) {
  registry.add<HTMLFormElement>(AtomicString("form"));
  registry.add<HTMLLabelElement>(AtomicString("label"));
  registry.add<HTMLInputElement>(AtomicString("input"));
  registry.add<HTMLButtonElement>(AtomicString("button"));
  registry.add<HTMLSelectElement>(AtomicString("select"));
  registry.add<HTMLDataListElement>(AtomicString("datalist"));
  registry.add<HTMLOptGroupElement>(AtomicString("optgroup"));
  registry.add<HTMLOptionElement>(AtomicString("option"));
  registry.add<HTMLTextAreaElement>(AtomicString("textarea"));
  registry.add<HTMLOutputElement>(AtomicString("output"));
  registry.add<HTMLProgressElement>(AtomicString("progress"));
  registry.add<HTMLMeterElement>(AtomicString("meter"));
  registry.add<HTMLFieldSetElement>(AtomicString("fieldset"));
  registry.add<HTMLLegendElement>(AtomicString("legend"));
  registry.add<HTMLSelectedContentElement>(AtomicString("selectedcontent"));

  static bool installed = false;
  if (installed) return;
  installed = true;
  for (const char* name : {"input", "button", "select", "textarea", "fieldset", "output"})
    registerParserElementHook(ns_names::kHTML, AtomicString(name), &controlHook);
  registerParserElementHook(ns_names::kHTML, AtomicString("option"), &optionHook);
  registerParserElementHook(ns_names::kHTML, AtomicString("select"), &selectHook);
  installFormAssociatedHooks();
  setDialogCloser([](dom::Element& dialog, const String& result) {  // <form method=dialog> (HTML §4.10.21.3 dialog method)
    if (HTMLDialogElement* d = asDialog(&dialog)) d->close(result);
  });
  setCommandHandler(&runInvokerCommandSteps);  // HTML §4.10.6: the command steps, with the dialog "is valid command" check
  js::setFormOwnerResolver(&resolveFormOwner);
}

}  // namespace web::html
