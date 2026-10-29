// Element class registration: HTML §4.11 interactive elements (details summary dialog) and the menu element
// (HTML §4.4.7, registered here with the interactive group).
#include "html/elements/html_element.h"
#include "html/elements/interactive/html_details_element.h"
#include "html/elements/interactive/html_dialog_element.h"
#include "html/elements/scripting/html_template_slot.h"

namespace web::html {

void registerInteractiveElements(ElementClassRegistry& registry) {
  // The details UA shadow tree is built once the element exists (it appends nodes, which takes references to the
  // host: not possible inside its constructor).
  registry.add(AtomicString("details"), [](dom::Document& d, const dom::QualifiedName& n, bool) -> RefPtr<HTMLElement> {
    RefPtr<HTMLDetailsElement> details = adoptRef(new HTMLDetailsElement(d, n));
    details->ensureShadowTree();
    return details;
  });
  registry.add<HTMLSummaryElement>(AtomicString("summary"));
  registry.add<HTMLDialogElement>(AtomicString("dialog"));
  registry.add<HTMLMenuElement>(AtomicString("menu"));
}

}  // namespace web::html
