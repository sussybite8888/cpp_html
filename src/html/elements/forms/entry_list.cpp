// HTML §4.10.21.4 constructing the entry list. Owner: html-forms-dom.
#include "html/forms/entry_list.h"

#include "dom/events/more_events.h"
#include "dom/node_traversal.h"
#include "html/elements/forms/form_associated_custom.h"
#include "html/elements/forms/html_form_element.h"
#include "html/forms/form_support.h"

namespace web::html {

using namespace forms;

std::optional<std::vector<FormDataEntry>> constructEntryList(dom::Element& form, dom::Element* submitter, ExceptionState& es,
                                                             const String& encodingName) {
  if (!isHTMLTag(&form, html_names::kForm)) {
    es.throwTypeError("The element is not a form.");
    return std::nullopt;
  }
  auto& f = static_cast<HTMLFormElement&>(form);
  // Step 1: the form's "constructing entry list" flag makes the algorithm non-re-entrant.
  if (f.constructingEntryList()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The form is already constructing its entry list.");
    return std::nullopt;
  }
  f.setConstructingEntryList(true);
  RefPtr<HTMLFormElement> keep(&f);
  std::vector<FormDataEntry> entries;
  // Step 5: the submittable elements whose form owner is the form, in tree order.
  dom::ContainerNode& root = static_cast<dom::ContainerNode&>(*f.treeRoot());
  for (dom::Element* e = dom::ElementTraversal::firstWithin(root); e; e = dom::ElementTraversal::next(*e, &root)) {
    ListedElement* l = listedElementOf(*e);
    if (!l || l->formOwner() != &f) continue;
    // 5.1-5.2: skip elements in a datalist and disabled elements.
    if (l->isActuallyDisabled()) continue;
    bool inDatalist = false;
    for (dom::Element* p = e->parentElement(); p; p = p->parentElement())
      if (isHTMLTag(p, html_names::kDatalist)) inDatalist = true;
    if (inDatalist) continue;
    if (isBuiltInControl(*e)) static_cast<HTMLFormControlElement*>(static_cast<HTMLElement*>(e))->appendEntries(entries, submitter, encodingName);
    else appendFormAssociatedEntries(*e, entries);
  }
  // Step 6: the `formdata` event lets listeners edit a FormData holding the entries.
  const FormDataBridge& bridge = formDataBridge();
  if (bridge.create && bridge.read) {
    WrappableRef data = bridge.create(entries);
    if (data.object) {
      dom::FormDataEvent::Init init;
      init.bubbles = true;
      init.formData = data;
      RefPtr<dom::FormDataEvent> event = dom::FormDataEvent::create(AtomicString("formdata"), init);
      f.dispatchEvent(*event);
      entries = bridge.read(*data.object);
    }
  }
  f.setConstructingEntryList(false);
  return entries;
}

}  // namespace web::html
