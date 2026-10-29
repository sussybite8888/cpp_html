// Element class registration: HTML §4.5 text-level semantics (a span br data time ins del q; em, strong, small, s, cite,
// dfn, abbr, code, var, samp, kbd, sub, sup, i, b, u, mark, ruby, rt, rp, bdi, bdo, wbr are plain HTMLElement).
#include "html/elements/html_element.h"
#include "html/elements/sections/html_sections.h"
#include "html/elements/text/html_text_elements.h"

namespace web::html {

void registerTextLevelElements(ElementClassRegistry& registry) {
  registry.add<HTMLAnchorElement>(AtomicString("a"));
  registry.add<HTMLSpanElement>(AtomicString("span"));
  registry.add<HTMLBRElement>(AtomicString("br"));
  registry.add<HTMLDataElement>(AtomicString("data"));
  registry.add<HTMLTimeElement>(AtomicString("time"));
  registry.add<HTMLModElement>(AtomicString("ins"));
  registry.add<HTMLModElement>(AtomicString("del"));
  registry.add<HTMLQuoteElement>(AtomicString("q"));
}

}  // namespace web::html
