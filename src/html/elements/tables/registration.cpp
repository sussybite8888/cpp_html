// Element class registration: HTML §4.9 tabular data.
#include "html/elements/html_element.h"
#include "html/elements/tables/html_table_elements.h"

namespace web::html {

void registerTableElements(ElementClassRegistry& registry) {
  registry.add<HTMLTableElement>(AtomicString("table"));
  registry.add<HTMLTableCaptionElement>(AtomicString("caption"));
  registry.add<HTMLTableColElement>(AtomicString("col"));
  registry.add<HTMLTableColElement>(AtomicString("colgroup"));
  for (const char* s : {"thead", "tbody", "tfoot"}) registry.add<HTMLTableSectionElement>(AtomicString(s));
  registry.add<HTMLTableRowElement>(AtomicString("tr"));
  registry.add<HTMLTableCellElement>(AtomicString("td"));
  registry.add<HTMLTableCellElement>(AtomicString("th"));
}

}  // namespace web::html
