// HTML §4.10.21.4 constructing the entry list. Owner: html-forms-dom.
// Wave-0 stub (w0-existing): forms contribute no entries yet; the
// re-entrancy rule is real.
#include "html/forms/entry_list.h"

#include <unordered_set>

#include "dom/element.h"

namespace web::html {

std::optional<std::vector<FormDataEntry>> constructEntryList(dom::Element& form, dom::Element* submitter, ExceptionState& es,
                                                             const String& encoding) {
  // Step 1: the form's "constructing entry list" flag.
  static std::unordered_set<const dom::Element*> constructing;
  if (constructing.count(&form)) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The form is already constructing its entry list.");
    return std::nullopt;
  }
  constructing.insert(&form);
  std::vector<FormDataEntry> entries;
  constructing.erase(&form);
  return entries;
}

}  // namespace web::html
